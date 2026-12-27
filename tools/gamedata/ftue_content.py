#!/usr/bin/env python3
"""Generate levels/ftue_v2/creatures.json and levels/ftue_v2/boss-encounters.json
from the already-extracted Soulwarden gamedata (creatures.json, loot-tables.json,
trigger-data.json) using build 22469132 FTUE vitals rows and ftue_v2 coordinates.

Idempotent: safe to re-run at any time.
"""
from __future__ import annotations

import json
import os
import zlib
from pathlib import Path


def name_crc(text: str) -> int:
    return zlib.crc32(text.lower().encode("utf-8")) & 0xFFFFFFFF


KIND_SPECS = [
    {
        "id": "Corrupted_Sailor_1H_Club_FTUE",
        "vitals": "Corrupted_Sailor_1H_Club_FTUE",
        "category": "Corrupted_Sailor_1H_Club_FTUE",
        "name": "Corrupted Mariner",
        "vitalsName": "Corrupted Mariner",
        "family": "Corrupted",
        "creatureType": "Solo_StarterBeach",
        "health": 0.6,
        "damage": 0.5,
        "level": 2,
        "slice": "slices/characters/corrupted_sailor_1h_club.dynamicslice",
    },
    {
        "id": "Legion_Legionnaire_FTUE",
        "vitals": "Legion_Legionnaire_FTUE",
        "category": "Legion_Legionnaire",
        "name": "Corrupted Legionnaire",
        "vitalsName": "Corrupted Legionnaire",
        "family": "Corrupted",
        "creatureType": "Solo",
        "health": 0.7,
        "damage": 0.55,
        "level": 2,
        "slice": "slices/characters/corrupted_legion_legionnaire_phantom_male.dynamicslice",
    },
    {
        "id": "Corruption_Entity_FTUE",
        "vitals": "Corruption_Entity_FTUE",
        "category": "Corruption_Entity_FTUE",
        "name": "Corrupted Entity",
        "vitalsName": "Corrupted Entity",
        "family": "Corrupted",
        "creatureType": "Solo",
        "health": 0.55,
        "damage": 0.45,
        "level": 2,
        "slice": "slices/characters/risen_corruption_entity.dynamicslice",
    },
    {
        "id": "Damned_Commander_FTUE",
        "vitals": "Damned_Commander_FTUE",
        "category": "Damned_Commander_FTUE",
        "name": "Corrupted Captain Thorpe",
        "vitalsName": "Corrupted Captain Thorpe",
        "family": "Corrupted",
        "creatureType": "Solo",
        "health": 1.6,
        "damage": 0.65,
        "level": 1,
        "slice": "slices/characters/damned_longswordsman_commander.dynamicslice",
    },
]

# Format 4 spawn point columns (14 elements):
# [id, kindIndex, level, x, y, z, respawnMin, respawnMax, yaw, leash, route, phaseMask, despawn, cooldownFlags]
SPAWN_SPECS = [
    # Burning Ship (3x Lv 2 Corrupted Mariners on the galleon deck / playerSpawn 479.49, 849.70, 89.53).
    # The deck floor of the navigation data is 89.37-89.53 here. The earlier z 83.66 put the Mariners on the
    # lower deck, about 5.7 m under the deck the player walks, and two of them (x 481.74 and x 484.10) stood
    # where the deck has no floor at all, so the player could not reach them (Smoke, 2026-12-26 21:18-21:20 CT).
    ("ftue-ship-mariner-0001", 0, 2, 478.20, 843.10, 89.38, 90.0, 120.0, 160.0, 24.0, None, 15, False, 0),
    ("ftue-ship-mariner-0002", 0, 2, 476.00, 846.00, 89.44, 90.0, 120.0, 180.0, 24.0, None, 15, False, 0),
    ("ftue-ship-mariner-0003", 0, 2, 474.00, 844.00, 89.53, 90.0, 120.0, 200.0, 24.0, None, 15, False, 0),
    # Cave / Ruins First Fight (Lv 2 Corrupted Legionnaire at FTUE_First_Fight_Trigger 690.18, 381.56, 27.37)
    ("ftue-ruins-legionnaire-0001", 1, 2, 690.18, 381.56, 27.37, 120.0, 150.0, 90.0, 28.0, None, 15, False, 0),
    # Ancient Chest Fight (Lv 2 Corrupted Legionnaire near FTUE_Chest_Discovery_Trigger 663.02, 407.28, 27.55)
    ("ftue-ruins-legionnaire-0002", 1, 2, 658.50, 405.00, 27.55, 120.0, 150.0, 45.0, 28.0, None, 15, False, 0),
    # Multi-Enemy Ruins Fight (1x Legionnaire + 3x Corrupted Entities near FTUE_Climb_Trigger / FTUE_Third_Fight_Trigger_Failsafe)
    ("ftue-ruins-legionnaire-0003", 1, 2, 592.00, 384.00, 20.53, 120.0, 150.0, 90.0, 30.0, None, 15, False, 0),
    ("ftue-ruins-entity-0001", 2, 2, 588.00, 382.00, 20.53, 120.0, 150.0, 75.0, 30.0, None, 15, False, 0),
    ("ftue-ruins-entity-0002", 2, 2, 574.00, 376.00, 23.28, 120.0, 150.0, 110.0, 30.0, None, 15, False, 0),
    ("ftue-ruins-entity-0003", 2, 2, 566.00, 371.00, 26.30, 120.0, 150.0, 130.0, 30.0, None, 15, False, 0),
    # Thorpe Arena (Lv 1 Corrupted Captain Thorpe at 483.27, 219.25, 20.36)
    ("ftue-boss-thorpe-0001", 3, 1, 483.27, 219.25, 22.22, 300.0, 360.0, 0.0, 32.0, None, 15, False, 0),
]


def main() -> int:
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR", Path.home() / ".local/share/soulwarden/gamedata"))
    main_creatures_path = gd_dir / "creatures.json"
    loot_tables_path = gd_dir / "loot-tables.json"
    ftue_dir = gd_dir / "levels" / "ftue_v2"
    level_json_path = ftue_dir / "level.json"

    if not ftue_dir.is_dir() or not level_json_path.is_file():
        raise RuntimeError(f"missing ftue_v2 level directory at {ftue_dir}")

    main_creatures = json.loads(main_creatures_path.read_text(encoding="utf-8"))
    loot_tables = json.loads(loot_tables_path.read_text(encoding="utf-8"))
    vitals_index = loot_tables.get("vitals", {})

    # Verify every FTUE vitals row exists in extracted build 22469132 loot-tables.json
    for spec in KIND_SPECS:
        if spec["vitals"].lower() not in vitals_index:
            raise RuntimeError(f"vitals row {spec['vitals']} missing from loot-tables.json")

    slices_by_path = {s["path"]: s for s in main_creatures["slices"]}
    ftue_slices = []
    ftue_kinds = []
    spawn_counts = {i: 0 for i in range(len(KIND_SPECS))}
    for sp in SPAWN_SPECS:
        spawn_counts[sp[1]] += 1

    for idx, spec in enumerate(KIND_SPECS):
        sl = slices_by_path.get(spec["slice"])
        if sl is None:
            raise RuntimeError(f"slice {spec['slice']} missing from main creatures.json")
        # Copy the slice cleanly without mutating main_creatures
        ftue_slices.append(json.loads(json.dumps(sl)))
        ftue_kinds.append({
            "id": spec["id"],
            "vitals": spec["vitals"],
            "category": spec["category"],
            "vitalsId": name_crc(spec["vitals"]),
            "categoryId": name_crc(spec["category"]),
            "name": spec["name"],
            "vitalsName": spec["vitalsName"],
            "family": spec["family"],
            "creatureType": spec["creatureType"],
            "health": spec["health"],
            "damage": spec["damage"],
            "level": spec["level"],
            "bodies": [[idx, 100]],
            "points": spawn_counts[idx],
        })

    spawn_points = [list(sp) for sp in SPAWN_SPECS]

    creatures_doc = {
        "format": 4,
        "world": "ftue_v2",
        "level": "ftue_v2",
        "center": [512.0, 512.0],
        "radius": 0.0,
        "regions": 1,
        "counts": {
            "spawnPoints": len(spawn_points),
            "kinds": len(ftue_kinds),
            "slices": len(ftue_slices),
            "routes": 0,
            "members": 0,
        },
        "levels": main_creatures["levels"],
        "slices": ftue_slices,
        "kinds": ftue_kinds,
        "spawnPoints": spawn_points,
        "routes": [],
        "projectiles": main_creatures.get("projectiles", []),
        "playerCapsule": main_creatures["playerCapsule"],
        "members": [],
        "keptOut": {},
    }

    creatures_out = ftue_dir / "creatures.json"
    creatures_text = json.dumps(creatures_doc, indent=1) + "\n"
    creatures_out.write_text(creatures_text, encoding="utf-8")

    # Lightweight FTUE Thorpe boss encounter (scaled for solo Lv 1-2; coin/XP handled by normal kill + 06_getoffbeach)
    thorpe_spec = KIND_SPECS[3]
    boss_doc = {
        "format": 1,
        "level": "ftue_v2",
        "mode": "",
        "expeditionName": "Soul Survivor (FTUE Prologue)",
        "bosses": [
            {
                "id": "thorpe",
                "spawnId": "ftue-boss-thorpe-0001",
                "vitalsId": thorpe_spec["vitals"],
                "vitalsCrc": name_crc(thorpe_spec["vitals"]),
                "name": thorpe_spec["name"],
                "role": "final_boss",
                "level": thorpe_spec["level"],
                "creatureType": thorpe_spec["creatureType"],
                "healthMod": thorpe_spec["health"],
                "damageMod": thorpe_spec["damage"],
                "position": [483.27, 219.25, 22.22],
                "yaw": 0.0,
                "triggerRadius": 24.0,
                "chestPosition": [484.24, 220.87, 21.36],
                "coinRewardCents": 0,
                "xpReward": 0,
                "requires": [],
            }
        ],
    }
    boss_out = ftue_dir / "boss-encounters.json"
    boss_out.write_text(json.dumps(boss_doc, indent=1) + "\n", encoding="utf-8")

    # Update level.json creatures part metadata
    level_doc = json.loads(level_json_path.read_text(encoding="utf-8"))
    level_doc.setdefault("parts", {})["creatures"] = {
        "file": "creatures.json",
        "bytes": creatures_out.stat().st_size,
        "spawnPoints": len(spawn_points),
        "kinds": len(ftue_kinds),
        "slices": len(ftue_slices),
        "memberKinds": 0,
    }
    level_json_path.write_text(json.dumps(level_doc, indent=1) + "\n", encoding="utf-8")

    print(
        f"ftue_content: wrote {creatures_out} ({len(spawn_points)} spawnPoints, {len(ftue_kinds)} kinds, "
        f"{len(ftue_slices)} slices, {creatures_out.stat().st_size} bytes) and {boss_out}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
