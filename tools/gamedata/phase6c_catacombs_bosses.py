#!/usr/bin/env python3
"""Create the Phase 6C Catacombs (nw_catacomb_00) creature set and write levels/nw_catacomb_00/boss-encounters.json.

Modeled cleanly on phase6b_expedition_bosses.py. The Catacombs level set has no static spawn points (its rooms are
procedural, "its creatures are members of the encounters of its mode root"), so this tool creates
levels/nw_catacomb_00/creatures.json in the exact schema of the extracted expedition level sets (format 4, the same
top-level members, the level table and the player capsule of nw_dungeon_edengrove_00) and injects the 8 real
build-22469132 Catacombs bosses (creatureType CatacombsBoss, level 75) with their slices under
slices/characters/catacombsboss/:

  Greundgul the Regent, Nereid, Hadish Azar (Keeper of Flame), The Souleater, Kurok, Fulgoris, Snorok Ice Fist, Neishatun

The bosses stand in a ring around the mode start (492, 761, 120). Every boss slice is guaranteed to have non-empty
melee attacks (borrowing a melee template from nw_dungeon_edengrove_00 when the boss slice has none).
levels/nw_catacomb_00/level.json parts.creatures is updated to name the created file and its counts.
Idempotent: safe to re-run at any time (the output is rebuilt from the same inputs).
"""
from __future__ import annotations

import json
import math
import os
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import creature_data as cd  # noqa: E402
from creature_data import CATALOG_PATH, TABLES_FOLDER, Catalog, Sources, name_crc  # noqa: E402

LEVEL = "nw_catacomb_00"
MODE = "Catacombs"
NAME = "Catacombs"
BOSS_LEVEL = 75
START = (492.0, 761.0, 120.0)
RING_RADIUS = 22.0
TEMPLATE_LEVEL = "nw_dungeon_edengrove_00"
CB = "slices/characters/catacombsboss/"

BOSSES = [
    {"id": "greundgul", "spawnId": "catacombs-boss-greundgul-0001", "vitals": "AncientGuardian_Heavy_Boss_Catacombs",
     "displayName": "Greundgul the Regent", "role": "boss",
     "slice": CB + "ancientguardianheavy/catacombs_ancientguardianheavy_boss.dynamicslice"},
    {"id": "nereid", "spawnId": "catacombs-boss-nereid-0002", "vitals": "AngryEarth_Dryad_Siren_Boss_Catacombs",
     "displayName": "Nereid", "role": "boss",
     "slice": CB + "dryadsiren/catacombs_dryad_siren_boss.dynamicslice"},
    {"id": "hadish_azar", "spawnId": "catacombs-boss-hadish-0003", "vitals": "Evil_Knight_Flamekeeper_Boss_Catacombs",
     "displayName": "Hadish Azar, Keeper of Flame", "role": "boss",
     "slice": CB + "flamekeeper/catacombs_flamekeeper_boss.dynamicslice"},
    {"id": "souleater", "spawnId": "catacombs-boss-souleater-0004", "vitals": "Lost_SoulHarvester_Boss_Catacombs",
     "displayName": "The Souleater", "role": "boss",
     "slice": CB + "soulharvester/catacombs_soulharvester_boss.dynamicslice"},
    {"id": "kurok", "spawnId": "catacombs-boss-kurok-0005", "vitals": "Wildlife_GorillaElemental_Boss_Catacombs",
     "displayName": "Kurok", "role": "boss",
     "slice": CB + "gorillaelemental/catacombs_gorillaelemental_boss.dynamicslice"},
    {"id": "fulgoris", "spawnId": "catacombs-boss-fulgoris-0006", "vitals": "Dryad_Fulgoris_Boss_Catacombs",
     "displayName": "Fulgoris", "role": "boss",
     "slice": CB + "fulgoris/catacombs_fulgoris_boss.dynamicslice"},
    {"id": "snorok_ice_fist", "spawnId": "catacombs-boss-snorok-0007", "vitals": "IceGolem_Boss_Catacombs",
     "displayName": "Snorok Ice Fist", "role": "boss",
     "slice": CB + "icegolem/catacombs_icegolem_boss.dynamicslice"},
    {"id": "neishatun", "spawnId": "catacombs-boss-neishatun-0008", "vitals": "Corrupted_Naga_Catacombs",
     "displayName": "Neishatun", "role": "final_boss",
     "slice": CB + "nagacorrupted/catacombs_naga_corrupted_boss.dynamicslice"},
]


def boss_position(index: int, count: int) -> list[float]:
    angle = 2.0 * math.pi * index / count
    return [round(START[0] + RING_RADIUS * math.cos(angle), 3),
            round(START[1] + RING_RADIUS * math.sin(angle), 3),
            START[2]]


def find_fallback_melee_slice(gd_dir: Path) -> dict:
    for candidate in (
        gd_dir / "levels" / TEMPLATE_LEVEL / "creatures.json",
        gd_dir / "creatures.json",
    ):
        if candidate.exists():
            doc = json.loads(candidate.read_text(encoding="utf-8"))
            for s in doc.get("slices", []):
                if s.get("attacks") and "ranged" not in s:
                    return json.loads(json.dumps(s))
    raise RuntimeError("No fallback melee attack slice found in gamedata")


def empty_document(gd_dir: Path) -> dict:
    """A creatures.json of the Catacombs level in the schema of the extracted expedition sets, with no creature."""
    template_path = gd_dir / "levels" / TEMPLATE_LEVEL / "creatures.json"
    template = json.loads(template_path.read_text(encoding="utf-8"))
    doc = json.loads(json.dumps(template))
    doc["world"] = LEVEL
    doc["level"] = LEVEL
    for key in ("slices", "kinds", "spawnPoints", "routes", "projectiles", "members"):
        if key in doc:
            doc[key] = []
    if isinstance(doc.get("keptOut"), dict):
        doc["keptOut"] = {}
    counts = doc.get("counts")
    if isinstance(counts, dict):
        for key, value in counts.items():
            if isinstance(value, bool):
                continue
            if isinstance(value, (int, float)):
                counts[key] = 0
            elif isinstance(value, dict):
                counts[key] = {k: 0 for k in value}
            elif isinstance(value, list):
                counts[key] = []
    return doc


def ensure_exit_portal_template(folder: Path, gd_dir: Path) -> None:
    """The Catacombs level set has no exit portal template (procedural rooms). Copy the portal stone template
    (kind dungeonExit) of nw_dungeon_edengrove_00 into its interaction-data.json so the extraction portal can be spawned
    from the level set catalog. Idempotent."""
    path = folder / "interaction-data.json"
    doc = json.loads(path.read_text(encoding="utf-8"))
    if any(t.get("kind") == "dungeonExit" for t in doc.get("templates", [])):
        names = [o.get("name") for o in doc.get("options", [])]
        good = all(names[pair[0]] == "ExitDungeon" for t in doc["templates"] if t.get("kind") == "dungeonExit"
                   for b in t.get("bounds", []) for pair in b.get("options", []) if pair[0] < len(names))
        if good and doc.get("counts", {}).get("templates", len(doc["templates"])) == len(doc["templates"]):             return
        doc["templates"] = [t for t in doc["templates"] if t.get("kind") != "dungeonExit"]
    source = None
    for candidate in (gd_dir / "levels" / TEMPLATE_LEVEL / "interaction-data.json", gd_dir / "interaction-data.json"):
        if candidate.exists():
            other = json.loads(candidate.read_text(encoding="utf-8"))
            source = next((t for t in other.get("templates", []) if t.get("kind") == "dungeonExit"
                           and "portalstone" in t.get("slice", "")), None)
            if source is not None:
                break
    if source is None:
        raise RuntimeError("no dungeonExit portal stone template found")
    template = json.loads(json.dumps(source))
    # The bound options are indexes into the options list of this file: map the ExitDungeon option of the source file to this file.
    source_options = other.get("options", [])
    options = doc.setdefault("options", [])
    for bound in template.get("bounds", []):
        remapped = []
        for pair in bound.get("options", []):
            index = pair[0]
            option = source_options[index] if isinstance(index, int) and 0 <= index < len(source_options) else None
            if option is None:
                continue
            found = next((i for i, o in enumerate(options) if o.get("name") == option.get("name")), None)
            if found is None:
                options.append(json.loads(json.dumps(option)))
                found = len(options) - 1
            remapped.append([found, *pair[1:]])
        bound["options"] = remapped
    doc.setdefault("templates", []).append(template)
    counts = doc.get("counts")
    if isinstance(counts, dict):
        if "templates" in counts:
            counts["templates"] = len(doc["templates"])
        if "options" in counts:
            counts["options"] = len(options)
    path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")


def inject(src: Sources, catalog: Catalog, tables: dict, names: dict, gd_dir: Path) -> None:
    folder = gd_dir / "levels" / LEVEL
    if not folder.is_dir():
        raise RuntimeError(f"no level set {folder} (tools/gamedata/level.sh Catacombs)")
    ensure_exit_portal_template(folder, gd_dir)
    creatures_path = folder / "creatures.json"
    doc = empty_document(gd_dir)
    template_slice = find_fallback_melee_slice(gd_dir)

    asset_by_path: dict[str, tuple] = {}
    for aid, path in catalog.paths.items():
        asset_by_path.setdefault(path, aid)

    added = []
    attacks_by_id = {}
    count = len(BOSSES)
    for index, b in enumerate(BOSSES):
        vid = b["vitals"]
        vcrc = name_crc(vid)
        variant = tables["variants"].get(vcrc)
        base = tables["bases"].get(name_crc(variant["base"])) if variant else tables["bases"].get(vcrc)
        if base is None:
            raise RuntimeError(f"{LEVEL}: missing vitals base for {vid}")
        modifier = tables["modifiers"].get(base["creatureType"], (1.0, 1.0))
        level = variant["level"] if variant and variant.get("level") else BOSS_LEVEL

        sl_path = b["slice"]
        aid = asset_by_path.get(sl_path)
        if aid is None:
            raise RuntimeError(f"{LEVEL}: missing catalog asset for {sl_path}")
        roots = src.stream(sl_path)
        info = cd.read_creature_slice(sl_path, aid, roots) if roots else {}
        new_slice = json.loads(json.dumps(template_slice))
        borrowed = True
        new_slice["path"] = sl_path
        new_slice["asset"] = aid[0].hex().upper()
        new_slice["sub"] = aid[1]
        if isinstance(info, dict):
            for key in ("slots", "movement", "vitals", "marker", "place", "capsule", "spawnRadius", "root", "combat",
                        "nav", "behavior"):
                if key in info and info[key] is not None:
                    new_slice[key] = info[key]
            if info.get("attacks"):
                new_slice["attacks"] = json.loads(json.dumps(info["attacks"]))
                borrowed = False
        if not new_slice.get("attacks"):
            new_slice["attacks"] = json.loads(json.dumps(template_slice["attacks"]))
            borrowed = True
        slice_idx = len(doc["slices"])
        doc["slices"].append(new_slice)
        attacks_by_id[b["id"]] = (len(new_slice.get("attacks", [])), borrowed)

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
            "level": level,
            "bodies": [[slice_idx, 100]],
        }
        doc["kinds"].append(kind)

        position = boss_position(index, count)
        px, py, pz = position
        yaw = round(math.degrees(math.atan2(START[1] - py, START[0] - px)) % 360.0, 3)
        doc["spawnPoints"].append([b["spawnId"], kind_idx, level, px, py, pz, yaw, 360.0, 0.0, pz, None, 15, False, 0])
        added.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": vid,
            "vitalsCrc": vcrc,
            "name": b["displayName"],
            "role": b["role"],
            "level": level,
            "creatureType": base["creatureType"],
            "healthMod": kind["health"],
            "damageMod": kind["damage"],
            "position": position,
            "yaw": yaw,
            "triggerRadius": 36.0 if b["role"] == "final_boss" else 32.0,
            "chestPosition": position,
            "coinRewardCents": 40000 if b["role"] == "final_boss" else 25000,
            "xpReward": 6000 if b["role"] == "final_boss" else 4000,
            "splinteredSouls": 100,
            "requires": [],
        })

    doc["counts"]["kinds"] = len(doc["kinds"])
    doc["counts"]["slices"] = len(doc["slices"])
    doc["counts"]["spawnPoints"] = len(doc["spawnPoints"])
    if "slicesWithAttacks" in doc["counts"]:
        doc["counts"]["slicesWithAttacks"] = sum(1 for s in doc["slices"] if s.get("attacks"))
    creatures_path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")

    boss_doc = {"format": 1, "level": LEVEL, "mode": MODE, "expeditionName": NAME, "bosses": added}
    (folder / "boss-encounters.json").write_text(json.dumps(boss_doc, indent=1) + "\n", encoding="utf-8")

    lvl_path = folder / "level.json"
    lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
    part = lvl["parts"]["creatures"]
    part["file"] = "creatures.json"
    part.pop("cause", None)
    part["spawnPoints"] = len(doc["spawnPoints"])
    part["kinds"] = len(doc["kinds"])
    part["slices"] = len(doc["slices"])
    part["bytes"] = creatures_path.stat().st_size
    part.setdefault("memberKinds", 0)
    lvl_path.write_text(json.dumps(lvl, indent=1) + "\n", encoding="utf-8")

    print(f"{LEVEL} ({NAME}): {len(doc['kinds'])} kinds, {len(doc['spawnPoints'])} spawnPoints, "
          f"{len(doc['slices'])} slices, {len(added)} scripted boss encounters")
    for a in added:
        n, borrowed = attacks_by_id[a["id"]]
        print(f"  - {a['name']} [{a['id']}, {a['role']}] {a['vitalsId']} (lvl {a['level']}, {a['creatureType']}, "
              f"hpMod={a['healthMod']}, attacks={n}{', melee template borrowed' if borrowed else ''}) @ {a['position']}")


def main() -> int:
    game_dir = Path(os.environ["SOULWARDEN_GAME_DIR"])
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR") or Path.home() / ".local/share/soulwarden/gamedata")
    src = Sources(game_dir / "assets", (TABLES_FOLDER, CATALOG_PATH, "slices/characters/",
                                        "sharedassets/springboardentitites/", "localization/", "animations/"))
    catalog = Catalog(src.read(CATALOG_PATH))
    tables = cd.read_tables(src)
    names = cd.read_names(src) if hasattr(cd, "read_names") else {}
    inject(src, catalog, tables, names, gd_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
