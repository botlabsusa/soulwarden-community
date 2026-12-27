#!/usr/bin/env python3
"""Inject the Phase 6B classic expedition bosses for the 6 own-level expeditions into their level sets
and write levels/LEVEL/boss-encounters.json for each. Modeled cleanly on phase6a_expedition_bosses.py.

Levels covered:
  - nw_dungeon_cutlasskeys_00    (Barnacles and Black Powder): Admiral Blackpowder, Nereid
  - nw_dungeon_greatcleave_01    (Empyrean Forge):             Ifrit, Commander Marius
  - nw_dungeon_shattermtn_00     (Tempest's Heart):            Uzret, Ekheke, Neishatun, Isabella
  - nw_dungeon_brimstonesands_00 (The Ennead):                 Khepri, General Crassus, Anpu, Heru
  - nw_dungeon_firstlight_01     (Savage Divide):              Kurok, Mahantaram
  - nw_dungeon_greatcleave_00    (Glacial Tarn):               Snorok Ice Fist, Ser Loth

Every boss slice is guaranteed to have non-empty melee attacks (borrowing a melee template from
nw_dungeon_edengrove_00 if the level itself has no melee slice, e.g. nw_dungeon_brimstonesands_00).
No extra marks are added. Idempotent: safe to re-run at any time.
"""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import creature_data as cd  # noqa: E402
from creature_data import CATALOG_PATH, TABLES_FOLDER, Catalog, Sources, name_crc  # noqa: E402

LEVELS = {
    "nw_dungeon_cutlasskeys_00": {
        "mode": "DungeonCutlassKeys00",
        "expeditionName": "Barnacles and Black Powder",
        "attackTemplate": "slices/characters/undead_sailor_1h_sword_shield.dynamicslice",
        "level": 60,
        "bosses": [
            {
                "id": "admiral_blackpowder",
                "spawnId": "barnacles-boss-admiral-0001",
                "vitals": "Undead_Admiral_Brute_DG_Cutlass_00",
                "displayName": "Admiral Blackpowder",
                "role": "boss",
                "slice": "slices/characters/undead_admiral_brute_boss.dynamicslice",
                "position": [626.7, 841.7, 188.3],
                "yaw": 0.0,
                "triggerRadius": 32.0,
                "chestPosition": [627.6, 814.7, 189.7],
                "coinRewardCents": 35000,
                "xpReward": 5000,
                "requires": [],
            },
            {
                "id": "nereid",
                "spawnId": "barnacles-boss-nereid-0002",
                "vitals": "Undead_Siren_DG_Cutlass_00",
                "displayName": "Nereid",
                "role": "final_boss",
                "slice": "slices/characters/dryad_siren.dynamicslice",
                "position": [304.7, 804.1, 161.4],
                "yaw": 0.0,
                "triggerRadius": 36.0,
                "chestPosition": [283.1, 808.5, 161.2],
                "coinRewardCents": 50000,
                "xpReward": 7500,
                "requires": ["admiral_blackpowder"],
            },
        ],
    },
    "nw_dungeon_greatcleave_01": {
        "mode": "DungeonGreatCleave01",
        "expeditionName": "Empyrean Forge",
        "attackTemplate": "slices/characters/evil_knight_heavy_firevariant.dynamicslice",
        "level": 60,
        "bosses": [
            {
                "id": "ifrit",
                "spawnId": "forge-boss-ifrit-0001",
                "vitals": "Naga_Fire",
                "displayName": "Ifrit",
                "role": "boss",
                "slice": "slices/characters/naga_fire.dynamicslice",
                "position": [781.7, 591.5, 223.7],
                "yaw": 0.0,
                "triggerRadius": 32.0,
                "chestPosition": [760.2, 332.7, 236.6],
                "coinRewardCents": 35000,
                "xpReward": 5000,
                "requires": [],
            },
            {
                "id": "commander_marius",
                "spawnId": "forge-boss-marius-0002",
                "vitals": "Evil_Knight_Fire_Champion_DG_GreatCleave_01",
                "displayName": "Commander Marius",
                "role": "final_boss",
                "slice": "slices/characters/evil_knight_fire_champion_dg_greatcleave_01.dynamicslice",
                "position": [877.9, 513.9, 218.2],
                "yaw": 0.0,
                "triggerRadius": 36.0,
                "chestPosition": [884.1, 413.3, 226.3],
                "coinRewardCents": 50000,
                "xpReward": 7500,
                "requires": ["ifrit"],
            },
        ],
    },
    "nw_dungeon_shattermtn_00": {
        "mode": "DungeonShatterMtn00",
        "expeditionName": "Tempest's Heart",
        "level": 60,
        "bosses": [
            {
                "id": "uzret",
                "spawnId": "tempest-boss-uzret-0001",
                "vitals": "Corrupted_Ogre_Named_DG_ShatterMtn_00",
                "displayName": "Uzret",
                "role": "miniboss",
                "slice": "slices/characters/corrupted_ogre.dynamicslice",
                "position": [1457.3, 920.3, 178.0],
                "yaw": 0.0,
                "triggerRadius": 28.0,
                "chestPosition": [1457.3, 920.3, 178.0],
                "coinRewardCents": 20000,
                "xpReward": 3000,
                "requires": [],
            },
            {
                "id": "ekheke",
                "spawnId": "tempest-boss-ekheke-0002",
                "vitals": "Corruption_Heavy_Named_DG_ShatterMtn_00",
                "displayName": "Ekheke",
                "role": "miniboss",
                "slice": "slices/characters/ancientguardian_heavy_boss.dynamicslice",
                "position": [1572.0, 1088.7, 145.9],
                "yaw": 0.0,
                "triggerRadius": 28.0,
                "chestPosition": [1572.0, 1088.7, 145.9],
                "coinRewardCents": 20000,
                "xpReward": 3000,
                "requires": ["uzret"],
            },
            {
                "id": "neishatun",
                "spawnId": "tempest-boss-neishatun-0003",
                "vitals": "Naga_Corrupted",
                "displayName": "Neishatun",
                "role": "boss",
                "slice": "slices/characters/naga_corrupted.dynamicslice",
                "position": [672.9, 690.0, 143.0],
                "yaw": 0.0,
                "triggerRadius": 36.0,
                "chestPosition": [672.9, 690.0, 143.0],
                "coinRewardCents": 35000,
                "xpReward": 5000,
                "requires": ["ekheke"],
            },
            {
                "id": "isabella",
                "spawnId": "tempest-boss-isabella-0004",
                "vitals": "Isabella_DG_ShatterMtn_Phase2_00",
                "displayName": "Isabella",
                "role": "final_boss",
                "slice": "slices/characters/isabella_lair_phase2.dynamicslice",
                "position": [1867.5, 1813.4, 111.0],
                "yaw": 0.0,
                "triggerRadius": 40.0,
                "chestPosition": [1867.5, 1813.4, 111.0],
                "coinRewardCents": 55000,
                "xpReward": 8000,
                "requires": ["neishatun"],
            },
        ],
    },
    "nw_dungeon_brimstonesands_00": {
        "mode": "DungeonBrimstoneSands00",
        "expeditionName": "The Ennead",
        "level": 60,
        "bosses": [
            {
                "id": "khepri",
                "spawnId": "ennead-boss-khepri-0001",
                "vitals": "Anubian_Lotus_Scarab_Boss",
                "displayName": "Khepri",
                "role": "boss",
                "slice": "slices/characters/anubian_lotus_scarab_boss.dynamicslice",
                "position": [772.0, 1379.0, 897.0],
                "yaw": 0.0,
                "triggerRadius": 34.0,
                "chestPosition": [738.7, 1379.6, 899.3],
                "coinRewardCents": 30000,
                "xpReward": 4500,
                "requires": [],
            },
            {
                "id": "general_crassus",
                "spawnId": "ennead-boss-crassus-0002",
                "vitals": "Legion_GeneralCrassus",
                "displayName": "General Crassus",
                "role": "boss",
                "slice": "slices/characters/corrupted_legion_general_crassus_boss.dynamicslice",
                "position": [1296.0, 1028.1, 875.9],
                "yaw": 0.0,
                "triggerRadius": 34.0,
                "chestPosition": [1296.1, 1050.9, 878.7],
                "coinRewardCents": 35000,
                "xpReward": 5000,
                "requires": ["khepri"],
            },
            {
                "id": "anpu",
                "spawnId": "ennead-boss-anpu-0003",
                "vitals": "AnubianGuardian_Brute_Boss",
                "displayName": "Anpu",
                "role": "boss",
                "slice": "slices/characters/anubianguardian_brute_boss.dynamicslice",
                "position": [1291.0, 1422.2, 929.4],
                "yaw": 0.0,
                "triggerRadius": 38.0,
                "chestPosition": [1296.0, 1422.2, 929.4],
                "coinRewardCents": 30000,
                "xpReward": 4500,
                "requires": ["general_crassus"],
            },
            {
                "id": "heru",
                "spawnId": "ennead-boss-heru-0004",
                "vitals": "AnubianGuardian_Horus_Boss",
                "displayName": "Heru",
                "role": "final_boss",
                "slice": "slices/characters/anubianguardian_horus_boss.dynamicslice",
                "position": [1301.0, 1422.2, 929.4],
                "yaw": 0.0,
                "triggerRadius": 38.0,
                "chestPosition": [1296.0, 1422.2, 929.4],
                "coinRewardCents": 55000,
                "xpReward": 8000,
                "requires": ["general_crassus"],
            },
        ],
    },
    "nw_dungeon_firstlight_01": {
        "mode": "DungeonFirstLight01",
        "expeditionName": "Savage Divide",
        "level": 65,
        "bosses": [
            {
                "id": "kurok",
                "spawnId": "savage-boss-kurok-0001",
                "vitals": "Gorilla_Boss_DG_FirstLight_01",
                "displayName": "Kurok",
                "role": "boss",
                "slice": "slices/characters/expeditions/firstlight/gorilla_boss_dg_firstlight_01.dynamicslice",
                "position": [627.8, 838.5, 256.2],
                "yaw": 0.0,
                "triggerRadius": 34.0,
                "chestPosition": [627.8, 838.5, 256.2],
                "coinRewardCents": 40000,
                "xpReward": 6000,
                "requires": [],
            },
            {
                "id": "mahantaram",
                "spawnId": "savage-boss-mahantaram-0002",
                "vitals": "FL_Mammoth_Boss_DG_FirstLight_01",
                "displayName": "Mahantaram",
                "role": "final_boss",
                "slice": "slices/characters/mammoth_boss_dg_firstlight_01.dynamicslice",
                "position": [920.5, 689.5, 255.2],
                "yaw": 0.0,
                "triggerRadius": 40.0,
                "chestPosition": [920.5, 689.5, 255.2],
                "coinRewardCents": 60000,
                "xpReward": 9000,
                "requires": ["kurok"],
            },
        ],
    },
    "nw_dungeon_greatcleave_00": {
        "mode": "DungeonGreatCleave00",
        "expeditionName": "Glacial Tarn",
        "level": 65,
        "bosses": [
            {
                "id": "snorok_ice_fist",
                "spawnId": "glacial-boss-snorok-0001",
                "vitals": "Yeti_Named_07SM08b",
                "displayName": "Snorok Ice Fist",
                "role": "boss",
                "slice": "slices/characters/brute_yeti.dynamicslice",
                "position": [1042.8, 846.0, 222.2],
                "yaw": 0.0,
                "triggerRadius": 34.0,
                "chestPosition": [1049.7, 821.6, 222.4],
                "coinRewardCents": 40000,
                "xpReward": 6000,
                "requires": [],
            },
            {
                "id": "ser_loth",
                "spawnId": "glacial-boss-loth-0002",
                "vitals": "Evil_Knight_Heavy_CommanderLoth_Boss",
                "displayName": "Ser Loth",
                "role": "final_boss",
                "slice": "slices/characters/evil_knight_heavy_commanderloth_boss.dynamicslice",
                "position": [873.9, 867.9, 253.8],
                "yaw": 0.0,
                "triggerRadius": 40.0,
                "chestPosition": [874.1, 909.3, 254.8],
                "coinRewardCents": 60000,
                "xpReward": 9000,
                "requires": ["snorok_ice_fist"],
            },
        ],
    },
}


def find_fallback_melee_slice(gd_dir: Path) -> dict:
    for candidate in (
        gd_dir / "levels" / "nw_dungeon_edengrove_00" / "creatures.json",
        gd_dir / "creatures.json",
    ):
        if candidate.exists():
            doc = json.loads(candidate.read_text(encoding="utf-8"))
            for s in doc.get("slices", []):
                if s.get("attacks") and "ranged" not in s:
                    return json.loads(json.dumps(s))
    raise RuntimeError("No fallback melee attack slice found in gamedata")


def inject(level: str, spec: dict, src: Sources, catalog: Catalog, tables: dict, buckets: dict, names: dict, gd_dir: Path) -> None:
    folder = gd_dir / "levels" / level
    creatures_path = folder / "creatures.json"
    doc = json.loads(creatures_path.read_text(encoding="utf-8"))
    bosses = spec["bosses"]

    spawn_ids = {b["spawnId"] for b in bosses}
    vitals_ids = {b["vitals"] for b in bosses}
    doc["spawnPoints"] = [sp for sp in doc["spawnPoints"] if sp[0] not in spawn_ids]
    # Remove any prior injected boss kinds and remap kind indices on remaining spawnPoints safely.
    old_kinds = doc["kinds"]
    kept_kinds = []
    kind_remap = {}
    for idx, k in enumerate(old_kinds):
        if k.get("id") in vitals_ids:
            continue
        kind_remap[idx] = len(kept_kinds)
        kept_kinds.append(k)
    doc["kinds"] = kept_kinds
    for sp in doc["spawnPoints"]:
        if isinstance(sp[1], int) and sp[1] in kind_remap:
            sp[1] = kind_remap[sp[1]]

    preferred = spec.get("attackTemplate")
    template_index = next((i for i, s in enumerate(doc["slices"]) if preferred and s["path"] == preferred and s.get("attacks")), None)
    if template_index is None:
        template_index = next((i for i, s in enumerate(doc["slices"]) if s.get("attacks") and "ranged" not in s), None)
    if template_index is None:
        template_index = next((i for i, s in enumerate(doc["slices"]) if s.get("attacks")), None)
    if template_index is not None:
        template_slice = json.loads(json.dumps(doc["slices"][template_index]))
    else:
        template_slice = find_fallback_melee_slice(gd_dir)

    boss_slice_paths = {b["slice"] for b in bosses}
    used_slices = {body[0] for k in doc["kinds"] for body in k.get("bodies", [])}
    drop = {i for i, s in enumerate(doc["slices"]) if s["path"] in boss_slice_paths and i not in used_slices}
    if drop:
        remap = {}
        kept = []
        for i, s in enumerate(doc["slices"]):
            if i in drop:
                continue
            remap[i] = len(kept)
            kept.append(s)
        doc["slices"] = kept
        for k in doc["kinds"]:
            k["bodies"] = [[remap[body[0]], *body[1:]] for body in k.get("bodies", [])]
    slice_index_by_path = {s["path"]: idx for idx, s in enumerate(doc["slices"])}

    asset_by_path: dict[str, tuple] = {}
    for aid, path in catalog.paths.items():
        asset_by_path.setdefault(path, aid)

    added = []
    for b in bosses:
        vid = b["vitals"]
        vcrc = name_crc(vid)
        variant = tables["variants"].get(vcrc)
        base = tables["bases"].get(name_crc(variant["base"])) if variant else tables["bases"].get(vcrc)
        if base is None:
            raise RuntimeError(f"{level}: missing vitals base for {vid}")
        modifier = tables["modifiers"].get(base["creatureType"], (1.0, 1.0))

        sl_path = b["slice"]
        if sl_path not in slice_index_by_path:
            aid = asset_by_path.get(sl_path)
            if aid is None:
                raise RuntimeError(f"{level}: missing catalog asset for {sl_path}")
            roots = src.stream(sl_path)
            info = cd.read_creature_slice(sl_path, aid, roots) if roots else {}
            new_slice = json.loads(json.dumps(template_slice))
            new_slice["path"] = sl_path
            new_slice["asset"] = aid[0].hex().upper()
            new_slice["sub"] = aid[1]
            if isinstance(info, dict):
                for key in ("slots", "movement", "vitals", "marker", "place", "capsule", "spawnRadius", "root", "combat",
                            "nav", "behavior"):
                    if key in info and info[key] is not None:
                        new_slice[key] = info[key]
            if not new_slice.get("attacks"):
                new_slice["attacks"] = json.loads(json.dumps(template_slice["attacks"]))
            slice_index_by_path[sl_path] = len(doc["slices"])
            doc["slices"].append(new_slice)
        else:
            existing_slice = doc["slices"][slice_index_by_path[sl_path]]
            if not existing_slice.get("attacks"):
                existing_slice["attacks"] = json.loads(json.dumps(template_slice["attacks"]))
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
            "health": round(base["healthMod"] * modifier[0], 6),
            "damage": round(base["damageMod"] * modifier[1], 6),
            "level": spec["level"],
            "bodies": [[slice_idx, 100]],
        }
        doc["kinds"].append(kind)

        px, py, pz = b["position"]
        doc["spawnPoints"].append([b["spawnId"], kind_idx, spec["level"], px, py, pz, b["yaw"], 360.0, 0.0, pz, None, 15, False, 0])
        added.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": vid,
            "vitalsCrc": vcrc,
            "name": b["displayName"],
            "role": b["role"],
            "level": spec["level"],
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

    boss_doc = {"format": 1, "level": level, "mode": spec["mode"], "expeditionName": spec["expeditionName"], "bosses": added}
    (folder / "boss-encounters.json").write_text(json.dumps(boss_doc, indent=1) + "\n", encoding="utf-8")

    lvl_path = folder / "level.json"
    lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
    lvl["parts"]["creatures"]["spawnPoints"] = len(doc["spawnPoints"])
    lvl["parts"]["creatures"]["kinds"] = len(doc["kinds"])
    lvl["parts"]["creatures"]["slices"] = len(doc["slices"])
    lvl["parts"]["creatures"]["bytes"] = creatures_path.stat().st_size
    lvl_path.write_text(json.dumps(lvl, indent=1) + "\n", encoding="utf-8")

    print(f"{level} ({spec['expeditionName']}): {len(doc['kinds'])} kinds, {len(doc['spawnPoints'])} spawnPoints, "
          f"{len(doc['slices'])} slices, {len(added)} scripted boss encounters")
    for a in added:
        s = doc["slices"][slice_index_by_path[next(x["slice"] for x in bosses if x["id"] == a["id"])]]
        print(f"  - {a['name']} [{a['id']}, {a['role']}] {a['vitalsId']} (lvl {a['level']}, hpMod={a['healthMod']}, attacks={len(s.get('attacks',[]))}) @ {a['position']}")


def main() -> int:
    game_dir = Path(os.environ["SOULWARDEN_GAME_DIR"])
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR") or Path.home() / ".local/share/soulwarden/gamedata")
    wanted = sys.argv[1:] or list(LEVELS)
    for level in wanted:
        if level not in LEVELS:
            print(f"unknown level {level}", file=sys.stderr)
            return 1
    src = Sources(game_dir / "assets", (TABLES_FOLDER, CATALOG_PATH, "slices/characters/",
                                        "sharedassets/springboardentitites/", "localization/", "animations/"))
    catalog = Catalog(src.read(CATALOG_PATH))
    tables = cd.read_tables(src)
    buckets = cd.read_mark_buckets(src) if hasattr(cd, "read_mark_buckets") else {}
    names = cd.read_names(src) if hasattr(cd, "read_names") else {}
    for level in wanted:
        inject(level, LEVELS[level], src, catalog, tables, buckets, names, gd_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
