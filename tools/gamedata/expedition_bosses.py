#!/usr/bin/env python3
"""Extract Starstone Barrows boss creature kinds (Alectos the Relentless & Greundgul the Regent)
from build 22469132 into levels/nw_dungeon_everfall_00/creatures.json and write
levels/nw_dungeon_everfall_00/boss-encounters.json (Phase 4B).
"""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import creature_data as cd
from creature_data import (
    CATALOG_PATH,
    TABLES_FOLDER,
    Catalog,
    Sources,
    kind_marks,
    name_crc,
)

BOSS_SPECS = [
    {
        "id": "alectos",
        "spawnId": "starstone-boss-alectos-0001",
        "vitals": "AncientGuardian_Mage_Named_DG_Everfall_00",
        "displayName": "Alectos the Relentless",
        "role": "miniboss",
        "slice": "slices/characters/expeditions/ancientguardian_mage_miniboss_ef.dynamicslice",
        "position": [574.21, 553.06, 331.26],
        "yaw": 180.0,
        "level": 35,
        "triggerRadius": 28.0,
        "chestPosition": [558.85, 554.81, 331.42],
        "coinRewardCents": 15000,
        "xpReward": 1800,
        "requires": [],
    },
    {
        "id": "greundgul",
        "spawnId": "starstone-boss-greundgul-0002",
        "vitals": "AncientGuardian_Heavy_Boss_Named_DG_Everfall_00",
        "displayName": "Greundgul the Regent",
        "role": "final_boss",
        "slice": "slices/characters/ancientguardian_heavy_boss.dynamicslice",
        "position": [369.0, 575.0, 335.0],
        "yaw": 0.0,
        "level": 35,
        "triggerRadius": 32.0,
        "chestPosition": [339.53, 575.86, 339.11],
        "coinRewardCents": 35000,
        "xpReward": 4200,
        "requires": ["alectos"],
    },
]


def main() -> int:
    game_dir = Path(os.environ["SOULWARDEN_GAME_DIR"])
    gd_dir = Path(os.environ["SOULWARDEN_GAMEDATA_DIR"])
    ef_dir = gd_dir / "levels" / "nw_dungeon_everfall_00"
    creatures_path = ef_dir / "creatures.json"
    doc = json.loads(creatures_path.read_text(encoding="utf-8"))

    src = Sources(
        game_dir / "assets",
        (
            TABLES_FOLDER,
            CATALOG_PATH,
            "slices/characters/",
            "sharedassets/springboardentitites/",
            "localization/",
            "animations/",
        ),
    )
    catalog = Catalog(src.read(CATALOG_PATH))
    tables = cd.read_tables(src)
    buckets = cd.read_mark_buckets(src) if hasattr(cd, "read_mark_buckets") else {}
    names = cd.read_names(src) if hasattr(cd, "read_names") else {}

    # Remove any prior boss entries if re-running idempotently
    boss_spawn_ids = {b["spawnId"] for b in BOSS_SPECS}
    boss_vitals_ids = {b["vitals"] for b in BOSS_SPECS}
    doc["spawnPoints"] = [sp for sp in doc["spawnPoints"] if sp[0] not in boss_spawn_ids]
    doc["kinds"] = [k for k in doc["kinds"] if k.get("id") not in boss_vitals_ids]

    slice_index_by_path = {s["path"]: idx for idx, s in enumerate(doc["slices"])}
    # Use a compatible existing slice template for fields we augment, while filling real asset/movement/vitals/capsule from the boss slice
    template_slice = json.loads(json.dumps(doc["slices"][0]))

    # Build asset lookup from catalog
    asset_by_path = {}
    for aid, path in catalog.paths.items():
        if path not in asset_by_path:
            asset_by_path[path] = aid

    added_bosses = []
    for b in BOSS_SPECS:
        vid = b["vitals"]
        vcrc = name_crc(vid)
        variant = tables["variants"].get(vcrc)
        base = tables["bases"].get(name_crc(variant["base"])) if variant else tables["bases"].get(vcrc)
        if base is None:
            raise RuntimeError(f"missing vitals base for {vid}")
        modifier = tables["modifiers"].get(base["creatureType"], (1.0, 1.0))

        sl_path = b["slice"]
        if sl_path not in slice_index_by_path:
            aid = asset_by_path.get(sl_path)
            if aid is None:
                raise RuntimeError(f"missing catalog asset for {sl_path}")
            roots = src.stream(sl_path)
            s_info = cd.read_creature_slice(sl_path, aid, roots) if roots else {}
            new_slice = json.loads(json.dumps(template_slice))
            new_slice["path"] = sl_path
            new_slice["asset"] = aid[0].hex().upper()
            new_slice["sub"] = aid[1]
            if isinstance(s_info, dict):
                for key in ("slots", "movement", "vitals", "marker", "place", "capsule", "spawnRadius", "root", "combat", "nav", "behavior"):
                    if key in s_info and s_info[key] is not None:
                        new_slice[key] = s_info[key]
            slice_idx = len(doc["slices"])
            doc["slices"].append(new_slice)
            slice_index_by_path[sl_path] = slice_idx
        else:
            slice_idx = slice_index_by_path[sl_path]

        vitals_name = names.get((variant or base)["name"].lstrip("@").lower(), "") or b["displayName"]
        kind_idx = len(doc["kinds"])
        kind = {
            "id": vid,
            "vitals": variant["id"] if variant else base["id"],
            "category": "",
            "vitalsId": vcrc,
            "categoryId": 0,
            "name": vitals_name,
            "vitalsName": vitals_name,
            "family": base["family"],
            "creatureType": base["creatureType"],
            "marks": kind_marks(base, buckets) if buckets else [],
            "health": round(base["healthMod"] * modifier[0], 6),
            "damage": round(base["damageMod"] * modifier[1], 6),
            "level": b["level"],
            "bodies": [[slice_idx, 100]],
        }
        doc["kinds"].append(kind)

        # Spawn point format matches existing creatures.json spawnPoints:
        # [id, kindIdx, level, x, y, z, yaw, respawnMin, respawnMax, leash, patrolIdx, homeIdx, spawnOnlyOnce, phaseMask]
        px, py, pz = b["position"]
        doc["spawnPoints"].append([
            b["spawnId"],
            kind_idx,
            b["level"],
            px,
            py,
            pz,
            b["yaw"],
            360.0,
            0.0,
            pz,
            None,
            15,
            False,
            0,
        ])
        added_bosses.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": vid,
            "vitalsCrc": vcrc,
            "name": vitals_name,
            "role": b["role"],
            "level": b["level"],
            "creatureType": base["creatureType"],
            "healthMod": kind["health"],
            "damageMod": kind["damage"],
            "position": b["position"],
            "yaw": b["yaw"],
            "triggerRadius": b["triggerRadius"],
            "chestPosition": b["chestPosition"],
            "coinRewardCents": b["coinRewardCents"],
            "xpReward": b["xpReward"],
            "requires": b["requires"],
        })

    doc["counts"]["kinds"] = len(doc["kinds"])
    doc["counts"]["slices"] = len(doc["slices"])
    doc["counts"]["spawnPoints"] = len(doc["spawnPoints"])
    creatures_path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")

    # Write boss-encounters.json alongside creatures.json
    boss_doc = {
        "format": 1,
        "level": "nw_dungeon_everfall_00",
        "mode": "DungeonShatteredObelisk",
        "expeditionName": "Starstone Barrows",
        "bosses": added_bosses,
    }
    (ef_dir / "boss-encounters.json").write_text(json.dumps(boss_doc, indent=1) + "\n", encoding="utf-8")

    # Update level.json counts
    lvl_path = ef_dir / "level.json"
    lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
    lvl["parts"]["creatures"]["spawnPoints"] = len(doc["spawnPoints"])
    lvl["parts"]["creatures"]["kinds"] = len(doc["kinds"])
    lvl["parts"]["creatures"]["slices"] = len(doc["slices"])
    lvl["parts"]["creatures"]["bytes"] = creatures_path.stat().st_size
    lvl_path.write_text(json.dumps(lvl, indent=1) + "\n", encoding="utf-8")

    print(f"Updated Starstone Barrows: {len(doc['kinds'])} kinds, {len(doc['spawnPoints'])} spawnPoints, {len(added_bosses)} scripted boss encounters:")
    for ab in added_bosses:
        print(f"  - {ab['name']} ({ab['vitalsId']}, {ab['creatureType']}, lvl {ab['level']}, hpMod={ab['healthMod']}, dmgMod={ab['damageMod']}) @ {ab['position']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
