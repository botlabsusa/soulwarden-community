#!/usr/bin/env python3
"""Inject the Phase 6A expedition bosses of Garden of Genesis (nw_dungeon_edengrove_00) and
The Lazarus Instrumentality (nw_dungeon_reekwater_00) into their level sets, and write
levels/LEVEL/boss-encounters.json for each (Phase 6A). Modeled on expedition_bosses.py (Phase 4B, Starstone Barrows).

The bosses are encounter entries of the level data (keptOut: "an entry of an encounter"), so the level tool does not
spawn them. This tool adds each boss as a creature kind with its real body slice and one spawn point at its encounter.

Vitals ids and body slices come from build 22469132:
  Taxodius                     Swamp_Dryad_Beast_Named_DG_Edengrove_00  (spawner DG_Edengrove_00_Nursery_Taxodius_Spawn_00)
  Alluvium Marl, the Caretaker Bog_Monster                              (encounter DG_Enc_Edengrove_00_BogMonster)
  The Blighted Greenskeeper    Naga_AngryEarth                          (encounter DG_Enc_Edengrove_00_NagaAngryEarth)
  Cilla                        Naga_AncientGuardian                     (encounter DG_Enc_Reekwater_00_Naga)
  Chardis                      Torso_Boss                               (encounter DG_Encounter_Reekwater_Boss)
Positions are the positions of the boss encounter spawners of the mode root (modeObjects of the level set).
Coin and XP rewards are private-server values in the scale of the Starstone Barrows rewards.

Idempotent: safe to re-run at any time.
Usage: SOULWARDEN_GAME_DIR=... [SOULWARDEN_GAMEDATA_DIR=...] tools/gamedata/phase6a_expedition_bosses.py [LEVEL ...]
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
    "nw_dungeon_edengrove_00": {
        "mode": "DungeonEdengrove00",
        "expeditionName": "Garden of Genesis",
        "attackTemplate": "slices/characters/swamp_dryad_beast.dynamicslice",
        "level": 60,
        "bosses": [
            {
                "id": "taxodius",
                "spawnId": "genesis-boss-taxodius-0001",
                "vitals": "Swamp_Dryad_Beast_Named_DG_Edengrove_00",
                "displayName": "Taxodius",
                "role": "miniboss",
                "slice": "slices/characters/swamp_dryad_beast.dynamicslice",
                "position": [673.2917, 1394.5449, 182.5896],
                "yaw": 0.0,
                "triggerRadius": 28.0,
                "chestPosition": [667.9433, 1423.7195, 183.305],
                "coinRewardCents": 20000,
                "xpReward": 3000,
                "requires": [],
            },
            {
                "id": "alluvium_marl",
                "spawnId": "genesis-boss-marl-0002",
                "vitals": "Bog_Monster",
                "displayName": "Alluvium Marl, the Caretaker",
                "role": "boss",
                "slice": "slices/characters/base_bog_monster.dynamicslice",
                "position": [807.0494, 1302.4036, 173.1696],
                "yaw": 0.0,
                "triggerRadius": 32.0,
                "chestPosition": [798.1804, 1261.1545, 173.167],
                "coinRewardCents": 30000,
                "xpReward": 4500,
                "requires": ["taxodius"],
            },
            {
                "id": "greenskeeper",
                "spawnId": "genesis-boss-greenskeeper-0003",
                "vitals": "Naga_AngryEarth",
                "displayName": "The Blighted Greenskeeper",
                "role": "final_boss",
                "slice": "slices/characters/naga_angry_earth.dynamicslice",
                "position": [477.6393, 1137.7905, 151.6329],
                "yaw": 0.0,
                "triggerRadius": 32.0,
                "chestPosition": [465.8328, 1121.0758, 151.8658],
                "coinRewardCents": 50000,
                "xpReward": 7500,
                "requires": ["alluvium_marl"],
            },
        ],
    },
    "nw_dungeon_reekwater_00": {
        "mode": "DungeonReekwater00",
        "expeditionName": "The Lazarus Instrumentality",
        "attackTemplate": "slices/characters/ancientguardian_reaver.dynamicslice",
        "level": 60,
        "bosses": [
            {
                "id": "cilla",
                "spawnId": "lazarus-boss-cilla-0001",
                "vitals": "Naga_AncientGuardian",
                "displayName": "Cilla",
                "role": "boss",
                "slice": "slices/characters/ancientguardian_naga.dynamicslice",
                "position": [720.9999, 681.0, 192.0],
                "yaw": 0.0,
                "triggerRadius": 30.0,
                "chestPosition": [719.0433, 666.2819, 192.8532],
                "coinRewardCents": 30000,
                "xpReward": 4500,
                "requires": [],
            },
            {
                "id": "chardis",
                "spawnId": "lazarus-boss-chardis-0002",
                "vitals": "Torso_Boss",
                "displayName": "Chardis",
                "role": "final_boss",
                "slice": "slices/characters/torso_boss.dynamicslice",
                "position": [923.981, 805.5938, 198.0],
                "yaw": 0.0,
                "triggerRadius": 36.0,
                "chestPosition": [968.3843, 815.4673, 198.0],
                "coinRewardCents": 50000,
                "xpReward": 7500,
                "requires": ["cilla"],
            },
        ],
    },
}


def inject(level: str, spec: dict, src: Sources, catalog: Catalog, tables: dict, buckets: dict, names: dict, gd_dir: Path) -> None:
    folder = gd_dir / "levels" / level
    creatures_path = folder / "creatures.json"
    doc = json.loads(creatures_path.read_text(encoding="utf-8"))
    bosses = spec["bosses"]

    spawn_ids = {b["spawnId"] for b in bosses}
    vitals_ids = {b["vitals"] for b in bosses}
    doc["spawnPoints"] = [sp for sp in doc["spawnPoints"] if sp[0] not in spawn_ids]
    doc["kinds"] = [k for k in doc["kinds"] if k.get("id") not in vitals_ids]

    slice_index_by_path = {s["path"]: idx for idx, s in enumerate(doc["slices"])}
    # The body slices of the bosses are not exported with their attacks by creature_data.read_creature_slice (the attacks come from
    # the action tables in build_document). Like expedition_bosses.py, a new boss slice starts as a copy of a slice of the level, so it
    # keeps that slice's actions and attacks. slices[0] can be a slice with no melee attack (the Genesis dryad archer, the Lazarus
    # javelineer): use the first slice of the level that has melee attacks instead.
    preferred = spec.get("attackTemplate")
    template_index = next((i for i, s in enumerate(doc["slices"]) if preferred and s["path"] == preferred and s.get("attacks")), None)
    if template_index is None:
        template_index = next((i for i, s in enumerate(doc["slices"]) if s.get("attacks") and "ranged" not in s), None)
    if template_index is None:
        template_index = next((i for i, s in enumerate(doc["slices"]) if s.get("attacks")), 0)
    template_slice = json.loads(json.dumps(doc["slices"][template_index]))
    # Idempotent re-run: drop boss slices added by an earlier run (no kind of the level uses them any more) so they are rebuilt.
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
            slice_index_by_path[sl_path] = len(doc["slices"])
            doc["slices"].append(new_slice)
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
        # [id, kindIdx, level, x, y, z, yaw, respawnMin, respawnMax, leash, patrolIdx, homeIdx, spawnOnlyOnce, phaseMask]
        doc["spawnPoints"].append([b["spawnId"], kind_idx, spec["level"], px, py, pz, b["yaw"], 360.0, 0.0, pz, None, 15, False, 0])
        added.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": vid,
            "vitalsCrc": vcrc,
            "name": vitals_name,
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
        print(f"  - {a['name']} [{a['id']}, {a['role']}] {a['vitalsId']} ({a['creatureType']}, lvl {a['level']}, "
              f"hpMod={a['healthMod']}, dmgMod={a['damageMod']}) @ {a['position']}")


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
