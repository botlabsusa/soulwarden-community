#!/usr/bin/env python3
"""Generate the 3 Phase 5A own-level Solo Soul Trial data sets:
  - levels/nw_ori_gc_questnihilo/     (QuestNihilo, Lv 48 Corrupted_Leviathan)
  - levels/nw_ori_eg_questmotherwell/ (QuestMotherwell, Lv 57 Elk_Motherwell_Stag)
  - levels/nw_ori_er_questliang/      (QuestLiang, Lv 58 Abominable_Liang_MSQ)

Uses authentic build 22469132 vitals rows, body slices, game-modes starts,
and portalstone exit templates from the already-extracted main gamedata.

Idempotent: safe to re-run at any time.
"""
from __future__ import annotations

import json
import os
import zlib
from pathlib import Path


def name_crc(text: str) -> int:
    return zlib.crc32(text.lower().encode("utf-8")) & 0xFFFFFFFF


TRIALS = [
    {
        "mode": "QuestNihilo",
        "level": "nw_ori_gc_questnihilo",
        "terrain": "coatlicue/nw_ori_gc_questnihilo",
        "start": [1033.0, 707.0, 169.5],
        "exit_pos": [1033.0, 700.0, 169.5],
        "boss_pos": [1033.0, 725.0, 169.5],
        "boss_yaw": 270.0,
        "detector_pos": [1033.0, 715.0, 169.5],
        "detector_radius": 90.0,
        "recipe_key": "5a000001-0000-4000-8000-000000000001/1001",
        "recipe_slice": "slices/encounters/msq/phase5a_questnihilo.dynamicslice",
        "recipe_asset": "5a000001000040008000000000000001",
        "root_entity": "00005A0100000001",
        "success_event": "",
        "boss": {
            "id": "Corrupted_Leviathan",
            "vitals": "Corrupted_Leviathan",
            "category": "Corrupted_Leviathan",
            "name": "Corrupted Leviathan",
            "vitalsName": "Corrupted Leviathan",
            "family": "Corrupted",
            "creatureType": "Named_Solo",
            "health": 2.4,
            "damage": 1.0,
            "level": 48,
            "member_slice": "slices/characters/phase5a_corrupted_leviathan.dynamicslice",
            "body_candidates": [
                "slices/worldevents/dunwood/gimmicks/arcanatarot/tarottower_bossfight/worldevent_ai_corrupted_entity_10223.dynamicslice",
                "slices/characters/risen_corruption_entity.dynamicslice",
            ],
        },
    },
    {
        "mode": "QuestMotherwell",
        "level": "nw_ori_eg_questmotherwell",
        "terrain": "coatlicue/nw_ori_eg_questmotherwell",
        "start": [1149.9, 925.3, 114.1],
        "exit_pos": [1146.0, 922.0, 114.1],
        "boss_pos": [1071.0, 829.0, 77.97],
        "boss_yaw": 45.0,
        "detector_pos": [1110.0, 877.0, 96.0],
        "detector_radius": 180.0,
        "recipe_key": "5a000002-0000-4000-8000-000000000002/1002",
        "recipe_slice": "slices/encounters/msq/phase5a_questmotherwell.dynamicslice",
        "recipe_asset": "5a000002000040008000000000000002",
        "root_entity": "00005A0200000001",
        "success_event": "",
        "boss": {
            "id": "Elk_Motherwell_Stag",
            "vitals": "Elk_Motherwell_Stag",
            "category": "Elk_Motherwell_Stag",
            "name": "Motherwell Guardian",
            "vitalsName": "Motherwell Guardian",
            "family": "AngryEarth",
            "creatureType": "Named_Solo",
            "health": 2.4,
            "damage": 1.0,
            "level": 57,
            "member_slice": "slices/characters/phase5a_elk_motherwell_stag.dynamicslice",
            "body_candidates": [
                "slices/characters/elk_elemental.dynamicslice",
                "slices/characters/elk_strange.dynamicslice",
                "slices/characters/elk.dynamicslice",
            ],
        },
    },
    {
        "mode": "QuestLiang",
        "level": "nw_ori_er_questliang",
        "terrain": "coatlicue/nw_ori_er_questliang",
        "start": [1034.3, 943.5, 130.0],
        "exit_pos": [1034.3, 950.0, 130.0],
        "boss_pos": [1034.3, 925.5, 130.0],
        "boss_yaw": 90.0,
        "detector_pos": [1034.3, 935.0, 130.0],
        "detector_radius": 90.0,
        "recipe_key": "5a000003-0000-4000-8000-000000000003/1003",
        "recipe_slice": "slices/encounters/msq/phase5a_questliang.dynamicslice",
        "recipe_asset": "5a000003000040008000000000000003",
        "root_entity": "00005A0300000001",
        "success_event": "99F_MSQ_08_Liang_Soul_Separation_interact",
        "boss": {
            "id": "Abominable_Liang_MSQ",
            "vitals": "Abominable_Liang_MSQ",
            "category": "Abominable_Liang_MSQ",
            "name": "Abominable Liang",
            "vitalsName": "Abominable Liang",
            "family": "Corrupted",
            "creatureType": "Named_Solo",
            "health": 2.4,
            "damage": 1.0,
            "level": 58,
            "member_slice": "slices/characters/phase5a_abominable_liang.dynamicslice",
            "body_candidates": [
                "slices/characters/namedcharacters/abominable_liang_msq_idle.dynamicslice",
                "slices/characters/corrupted_dynasty_warrior.dynamicslice",
            ],
        },
    },
]


def pick_slice(slices_by_path: dict, candidates: list[str]) -> dict:
    for c in candidates:
        if c in slices_by_path:
            return json.loads(json.dumps(slices_by_path[c]))
    raise RuntimeError(f"none of candidate slices found: {candidates}")


def build_trial(gd_dir: Path, main_creatures: dict, main_ia: dict, trial: dict) -> None:
    level = trial["level"]
    mode = trial["mode"]
    out_dir = gd_dir / "levels" / level
    out_dir.mkdir(parents=True, exist_ok=True)

    slices_by_path = {s["path"]: s for s in main_creatures["slices"]}
    boss = trial["boss"]
    body_slice = pick_slice(slices_by_path, boss["body_candidates"])
    body_path = body_slice["path"]

    # 1. creatures.json (format 4, member kind for encounter recipe)
    creatures_doc = {
        "format": 4,
        "world": level,
        "level": level,
        "center": [trial["start"][0], trial["start"][1]],
        "radius": 0.0,
        "regions": 1,
        "counts": {
            "spawnPoints": 0,
            "kinds": 1,
            "slices": 1,
            "routes": 0,
            "members": 1,
        },
        "levels": main_creatures["levels"],
        "slices": [body_slice],
        "kinds": [
            {
                "id": boss["id"],
                "vitals": boss["vitals"],
                "category": boss["category"],
                "vitalsId": name_crc(boss["vitals"]),
                "categoryId": name_crc(boss["category"]),
                "name": boss["name"],
                "vitalsName": boss["vitalsName"],
                "family": boss["family"],
                "creatureType": boss["creatureType"],
                "health": boss["health"],
                "damage": boss["damage"],
                "level": boss["level"],
                "bodies": [[0, 100]],
                "points": 0,
                "member": boss["member_slice"],
            }
        ],
        "spawnPoints": [],
        "routes": [],
        "projectiles": main_creatures.get("projectiles", {}),
        "playerCapsule": main_creatures.get("playerCapsule", {"radius": 0.4, "height": 1.8}),
        "members": [[boss["member_slice"], 0, ""]],
        "keptOut": {},
    }
    creatures_bytes = json.dumps(creatures_doc, indent=1).encode("utf-8")
    (out_dir / "creatures.json").write_bytes(creatures_bytes)

    # 2. interaction-data.json (format 6, with portalstone dungeonExit template + exit option)
    exit_option = None
    for opt in main_ia.get("options", []):
        if opt.get("name") == "LeaveDungeon" or opt.get("action") == 74:
            exit_option = json.loads(json.dumps(opt))
            break
    if exit_option is None:
        exit_option = {
            "name": "LeaveDungeon",
            "id": name_crc("LeaveDungeon"),
            "action": 74,
            "committed": False,
            "delay": 0.0,
            "hold": 0.5,
            "instantCancel": False,
            "cooldown": 0,
            "maxUsage": 0.0,
            "inactive": 0.0,
            "requiredLevel": 0,
            "requiredItem": "",
            "requiredItemCount": 0,
            "requiredCurrency": 0,
            "requiredAchievement": -1,
            "statusRules": False,
        }

    exit_slice = "slices/interactobjects/portalstone/interactobject_portalstone.dynamicslice"
    exit_asset = "104489b77cef556d9e94ef97a431d818"
    ia_doc = {
        "format": 6,
        "world": level,
        "level": level,
        "counts": {
            "regions": 1,
            "layers": 1,
            "placements": 1,
            "placementsWithSlice": 1,
            "objects": 1,
            "bounds": 1,
            "options": 1,
            "unresolvedBounds": 0,
            "unknownOptions": 0,
            "byKind": {"dungeonExit": 1},
            "byOption": {exit_option["name"]: 1},
            "templates": 0,
            "spawned": 0,
            "fixtures": 0,
            "lootContainers": 0,
            "encounterObjects": 0,
            "instanceObjects": 0,
            "modeObjects": 0,
            "checkpoints": 0,
            "exitPortals": 1,
        },
        "excluded": {},
        "modeObjects": [],
        "checkpoints": [],
        "exitPortals": [],
        "unresolved": {},
        "options": [exit_option],
        "achievements": [],
        "templates": [],
        "spawned": [],
        "fixtures": {},
        "lootContainers": {},
        "objects": [
            {
                "key": f"{level}/exit_portal",
                "kind": "dungeonExit",
                "slice": exit_slice,
                "asset": exit_asset,
                "sub": 2,
                "actor": "bf57e29f126c61080000000000000000",
                "region": "r_+00_+00",
                "position": trial["exit_pos"],
                "assembly": None,
                "bounds": [
                    {
                        "slot": 2,
                        "component": "187d9ceadd649ea9",
                        "position": trial["exit_pos"],
                        "rangeSq": 100.0,
                        "capacity": -1,
                        "lineOfSight": False,
                        "arcRequired": False,
                        "arc": 180.0,
                        "options": [[0, "08616c129fe257bf"]],
                        "lore": -1,
                        "requires": {},
                        "target": "20df08fd7d46f668",
                    }
                ],
                "mode": {"mode": mode, "map": mode},
            }
        ],
        "personsApart": [],
        "encounterObjects": {},
        "claims": {},
        "instanceObjects": {},
    }
    ia_bytes = json.dumps(ia_doc, indent=1).encode("utf-8")
    (out_dir / "interaction-data.json").write_bytes(ia_bytes)

    # 3. encounter-data.json (format 3, non-refused solo boss trial recipe)
    det_pos = trial["detector_pos"]
    det_r = trial["detector_radius"]
    enc_doc = {
        "format": 3,
        "world": level,
        "counts": {
            "recipes": 1,
            "taken": 1,
            "refused": 0,
            "members": 1,
            "instanceObjects": 0,
        },
        "members": {
            boss["member_slice"]: {
                "kind": "creature",
                "vitals": boss["vitals"],
                "category": boss["category"],
                "level": boss["level"],
                "body": body_path,
                "bodySlices": [body_path],
                "direct": True,
                "phases": [],
            }
        },
        "recipes": [
            {
                "key": trial["recipe_key"],
                "slice": trial["recipe_slice"],
                "asset": trial["recipe_asset"],
                "sub": 2,
                "root": trial["root_entity"],
                "rootName": f"{mode}_Root",
                "layer": mode,
                "mode": mode,
                "map": mode,
                "daily": False,
                "position": det_pos,
                "rotation": [0.0, 0.0, 0.0, 1.0],
                "yaw": 0.0,
                "slots": {"manager": 2, "objectives": 3, "place": 4},
                "manager": {
                    "aggroDelay": 0.0,
                    "autoActivate": True,
                    "autoActivateDelayMs": 0,
                    "autoPerceiveParticipants": False,
                    "destroyOnCompletion": True,
                    "gracePeriod": 10,
                    "overrideAggroDelay": True,
                    "resetEvent": "Reset_Encounter",
                    "resetOnSpawnError": False,
                },
                "tracker": {"addedEvent": "", "component": "3FC10686469B2752", "grace": 10},
                "detector": {
                    "filter": "OnlyPlayerTarget",
                    "radius": det_r,
                    "sphere": True,
                    "shapes": [
                        {
                            "shape": "sphere",
                            "center": [0.0, 0.0, 0.0],
                            "radius": det_r,
                        }
                    ],
                },
                "detectorFromMode": False,
                "parent": {
                    "kind": "area",
                    "maintainPopulation": False,
                    "spawnOnEnable": True,
                    "liveCount": 1,
                    "respawnMin": 60.0,
                    "respawnMax": 60.0,
                },
                "successEvent": trial["success_event"],
                "season": "",
                "stageOrder": [0, 1, 2],
                "stages": [
                    {
                        "name": "Phase00 - Spawn Boss",
                        "entity": "0000000000000101",
                        "component": "0000000000000201",
                        "slot": 10,
                        "userWave": True,
                        "objective": {
                            "type": "SliceSpawnedObjective",
                            "trackedSlice": boss["member_slice"],
                            "requiredCount": 1,
                            "timeLimit": 0.0,
                            "succeedOnTimeout": False,
                            "failureCondition": False,
                            "title": "",
                            "description": "",
                            "more": [],
                        },
                        "children": [],
                        "childrenOptional": False,
                        "startActions": [],
                        "endActions": [],
                        "spawns": [
                            {
                                "member": boss["member_slice"],
                                "alias": "",
                                "skip": False,
                                "delay": 0.0,
                                "count": 1,
                                "locations": [
                                    {
                                        "position": trial["boss_pos"],
                                        "yaw": trial["boss_yaw"],
                                    }
                                ],
                            }
                        ],
                    },
                    {
                        "name": f"Phase01 - Defeat {boss['name']}",
                        "entity": "0000000000000102",
                        "component": "0000000000000202",
                        "slot": 11,
                        "userWave": True,
                        "objective": {
                            "type": "SliceDestroyedObjective",
                            "trackedSlice": boss["member_slice"],
                            "requiredCount": 1,
                            "timeLimit": 0.0,
                            "succeedOnTimeout": False,
                            "failureCondition": False,
                            "title": f"Defeat {boss['name']}",
                            "description": f"Defeat {boss['name']}",
                            "more": [],
                        },
                        "children": [],
                        "childrenOptional": False,
                        "startActions": [],
                        "endActions": [],
                        "spawns": [],
                    },
                    {
                        "name": "Phase02 - Clean Up",
                        "entity": "0000000000000103",
                        "component": "0000000000000203",
                        "slot": 12,
                        "userWave": False,
                        "objective": {
                            "type": "none",
                            "end": "start",
                            "timeLimit": 0.0,
                            "succeedOnTimeout": False,
                            "failureCondition": False,
                            "title": "",
                            "description": "",
                            "more": [],
                        },
                        "children": [],
                        "childrenOptional": False,
                        "startActions": [],
                        "endActions": [],
                        "spawns": [],
                    },
                ],
                "refused": [],
            }
        ],
        "instanceObjects": [],
    }
    enc_bytes = json.dumps(enc_doc, indent=1).encode("utf-8")
    (out_dir / "encounter-data.json").write_bytes(enc_bytes)

    # 4. level.json (format 1)
    level_doc = {
        "format": 1,
        "tool": 2,
        "level": level,
        "terrain": trial["terrain"],
        "maps": [mode],
        "modes": [mode],
        "parts": {
            "creatures": {
                "file": "creatures.json",
                "bytes": len(creatures_bytes),
                "spawnPoints": 0,
                "kinds": 1,
                "slices": 1,
                "memberKinds": 1,
            },
            "navigation": {"folder": None, "bytes": 0, "regions": 0},
            "heights": {"folder": None, "bytes": 0},
            "interactions": {
                "file": "interaction-data.json",
                "bytes": len(ia_bytes),
                "objects": 1,
                "byKind": {"dungeonExit": 1},
            },
            "chests": {"file": None, "chests": 0},
            "encounters": {
                "file": "encounter-data.json",
                "bytes": len(enc_bytes),
                "recipes": 1,
                "taken": 1,
            },
        },
        "bytes": len(creatures_bytes) + len(ia_bytes) + len(enc_bytes),
    }
    (out_dir / "level.json").write_text(json.dumps(level_doc, indent=1) + "\n", encoding="utf-8")
    print(f"Generated {out_dir}: boss={boss['id']} (Lv {boss['level']}, slice={body_path})")


def main() -> int:
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR", Path.home() / ".local/share/soulwarden/gamedata"))
    main_creatures = json.loads((gd_dir / "creatures.json").read_text(encoding="utf-8"))
    main_ia = json.loads((gd_dir / "interaction-data.json").read_text(encoding="utf-8"))
    for trial in TRIALS:
        build_trial(gd_dir, main_creatures, main_ia, trial)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

