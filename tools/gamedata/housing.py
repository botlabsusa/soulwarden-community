#!/usr/bin/env python3
"""Extract Player Housing data (HouseTypeData + HousingItems + HousingItemsMTX + Settlement House Plots)
into housing-data.json.

Reads javelindata_housetypes.datasheet, javelindata_housingitems.datasheet,
mtx/javelindata_housingitems_mtx.datasheet, and all Aeternum settlement capital slices
(Structures/Settlements/V2_Settlements/*_Complete -> slices/housing/plots/*) from the game
pak files and writes GAMEDATA_DIR/housing-data.json for soulwarden-backend (Phase 3C / 4B).
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import sys
import zlib
from pathlib import Path

from appearance_tables import Failure  # noqa: E402
from creature_data import (  # noqa: E402
    CATALOG_PATH,
    COMPONENTS_FIELD,
    ENTITY_TYPE,
    NAME_FIELD,
    SLICE_FIELD,
    TABLES_FOLDER,
    WORLD_TRANSFORM_FIELD,
    Catalog,
    Sources,
    asset_id,
    find_field,
    matrix_of,
    walk,
)
from item_catalog import Sheet, sheet_type  # noqa: E402

OUTPUT_NAME = "housing-data.json"
HOUSE_TYPES_SHEET = "javelindata_housetypes.datasheet"
HOUSING_ITEMS_SHEETS = (
    "javelindata_housingitems.datasheet",
    "mtx/javelindata_housingitems_mtx.datasheet",
)
REGIONS_PREFIX = "sharedassets/coatlicue/newworld_vitaeeterna/regions/"
SETTLEMENTS_PREFIX = "slices/structures/settlements/"
PLOTS_PREFIX = "slices/housing/plots/"
WANTED = (TABLES_FOLDER, CATALOG_PATH, REGIONS_PREFIX, SETTLEMENTS_PREFIX, PLOTS_PREFIX)

# Known trophy bonus group tags (unique 1-per-house per group, 5 trophies total per house).
TROPHY_GROUP_SUFFIX = "Bonus"

# Map settlement capital slice base name -> (territoryId, display settlement name)
SETTLEMENT_TERRITORIES: dict[str, tuple[int, str]] = {
    "fortress_brightwood_complete": (2, "Brightwood"),
    "settlement_northwindsward_complete": (4, "Everfall"),
    "settlement_reekwater_complete": (5, "Reekwater"),
    "settlement_southwindsward_complete": (6, "Windsward"),
    "ebonscale_reach_settlement_complete": (8, "Ebonscale Reach"),
    "settlement_windswardshores_complete": (10, "Cutlass Keys"),
    "settlement_morrowtide_complete": (11, "Mourningdale"),
    "pirate_footprint_a_monarchsbluffs_complete": (12, "Monarch's Bluffs"),
    "shanty_weaversfen_complete": (13, "Weaver's Fen"),
    "edengrove_settlement_complete": (14, "Edengrove"),
    "settlement_eastconsolation_complete": (15, "Restless Shore"),
    "brimstone_sands_settlement_complete": (16, "Brimstone Sands"),
    "durevos_settlement_complete": (17, "Nighthaven"),
}


def lower_crc(text: str) -> int:
    return zlib.crc32(text.strip().lower().encode("utf-8")) & 0xFFFFFFFF


def fnv1a_64(text: str) -> int:
    h = 0xCBF29CE484222325
    for b in text.strip().lower().encode("utf-8"):
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h or 1


def as_int(val) -> int:
    if val in ("", None, False):
        return 0
    if isinstance(val, bool):
        return 1 if val else 0
    try:
        return int(round(float(val)))
    except (ValueError, TypeError):
        return 0


def as_str(val) -> str:
    if val in (None, False):
        return ""
    if isinstance(val, float) and val == 0.0:
        return ""
    return str(val).strip()


def parse_tag_limits(raw: str) -> dict[str, int]:
    limits: dict[str, int] = {}
    cleaned = raw.replace("&#13;", "").replace("&#10;", "").replace("\r", "").replace("\n", "")
    for part in cleaned.split(","):
        part = part.strip()
        if not part or ":" not in part:
            continue
        k, v = part.split(":", 1)
        k = k.strip()
        try:
            limits[k] = int(v.strip())
        except ValueError:
            pass
    return limits


def parse_housing_tags(raw: str) -> list[str]:
    cleaned = raw.replace("&#13;", "").replace("&#10;", "").strip()
    if not cleaned:
        return []
    return [t.strip() for t in cleaned.split("+") if t.strip()]


def quat_rotate(q: dict, v: tuple[float, float, float]) -> tuple[float, float, float]:
    qx, qy, qz, qw = float(q.get("x", 0.0)), float(q.get("y", 0.0)), float(q.get("z", 0.0)), float(q.get("w", 1.0))
    vx, vy, vz = v
    tx = 2.0 * (qy * vz - qz * vy)
    ty = 2.0 * (qz * vx - qx * vz)
    tz = 2.0 * (qx * vy - qy * vx)
    return (
        vx + qw * tx + (qy * tz - qz * ty),
        vy + qw * ty + (qz * tx - qx * tz),
        vz + qw * tz + (qx * ty - qy * tx),
    )


def quat_yaw_deg(q: dict) -> float:
    qx, qy, qz, qw = float(q.get("x", 0.0)), float(q.get("y", 0.0)), float(q.get("z", 0.0)), float(q.get("w", 1.0))
    siny = 2.0 * (qw * qz + qx * qy)
    cosy = 1.0 - 2.0 * (qy * qy + qz * qz)
    return math.degrees(math.atan2(siny, cosy))


def extract_settlement_plots(src: Sources) -> list[dict]:
    cat_raw = src.read(CATALOG_PATH)
    if cat_raw is None:
        return []
    catalog = Catalog(cat_raw)

    settlements = []
    for cf in sorted(src.entries):
        if not (cf.startswith(REGIONS_PREFIX) and cf.endswith(".capitals.json")):
            continue
        raw = src.read(cf)
        if not raw or b"Structures/Settlements/" not in raw:
            continue
        for c in json.loads(raw).get("Capitals", []):
            sn = str(c.get("sliceName") or "")
            if "structures/settlements/" in sn.lower():
                settlements.append((sn, c.get("worldPosition") or {}, c.get("rotation") or {}))

    plots: list[dict] = []
    seen_plot_ids: set[int] = set()
    for sn, wp, rot in settlements:
        base = sn.split("/")[-1].lower()
        territory_id, settlement_name = SETTLEMENT_TERRITORIES.get(base, (0, sn.split("/")[-1]))
        spath = f"slices/{sn.lower()}.dynamicslice"
        roots = src.stream(spath)
        if not roots:
            continue
        base_yaw = quat_yaw_deg(rot)
        for root in roots:
            for el in walk(root):
                if el.type_id != ENTITY_TYPE:
                    continue
                name_el = next((ch for ch in el.children if ch.name == NAME_FIELD), None)
                ename = name_el.value.decode("utf-8", "ignore").rstrip("\x00") if (name_el and name_el.value) else ""
                listed = next((ch for ch in el.children if ch.name == COMPONENTS_FIELD), None)
                if not listed:
                    continue
                mat = None
                slice_ref = None
                for comp in listed.children:
                    tf = find_field(comp, WORLD_TRANSFORM_FIELD)
                    if tf is not None and mat is None:
                        mat = matrix_of(tf.value)
                    for n in walk(comp):
                        if n.name == SLICE_FIELD and slice_ref is None:
                            slice_ref = asset_id(n)
                if not slice_ref:
                    continue
                plot_slice = catalog.path(slice_ref)
                if not plot_slice or "housing/plots/" not in plot_slice.lower():
                    continue
                lx, ly, lz = (mat[3], mat[7], mat[11]) if mat else (0.0, 0.0, 0.0)
                local_yaw = math.degrees(math.atan2(mat[4], mat[0])) if mat else 0.0
                rx, ry, rz = quat_rotate(rot, (lx, ly, lz))
                wx = float(wp.get("x", 0.0)) + rx
                wy = float(wp.get("y", 0.0)) + ry
                wz = float(wp.get("z", 0.0)) + rz
                yaw = (base_yaw + local_yaw) % 360.0

                praw = src.read(plot_slice)
                m = re.search(rb"HouseTypeTier([1-5])", praw) if praw else None
                if m:
                    tier = int(m.group(1))
                else:
                    m2 = re.search(r"tier[_-]?([1-5])", plot_slice, re.I)
                    tier = int(m2.group(1)) if m2 else 1
                house_type_id = f"HouseTypeTier{tier}"

                pid = fnv1a_64(plot_slice)
                while pid in seen_plot_ids:
                    pid += 1
                seen_plot_ids.add(pid)

                plots.append({
                    "plotId": pid,
                    "address": ename or Path(plot_slice).stem,
                    "settlement": settlement_name,
                    "territoryId": territory_id,
                    "houseTypeId": house_type_id,
                    "tier": tier,
                    "position": [round(wx, 3), round(wy, 3), round(wz, 3)],
                    "yaw": round(yaw, 2),
                    "slice": plot_slice,
                })

    plots.sort(key=lambda x: (x["territoryId"], x["address"], x["plotId"]))
    return plots


def build(game_dir: Path) -> dict:
    src = Sources(game_dir / "assets", WANTED)

    # 1. House types (tiers 1..5)
    types_path = f"{TABLES_FOLDER}{HOUSE_TYPES_SHEET}"
    types_raw = src.read(types_path)
    if types_raw is None:
        raise Failure(f"missing datasheet: {types_path}")
    if sheet_type(types_raw) != "HouseTypeData":
        raise Failure(f"unexpected sheet type for {HOUSE_TYPES_SHEET}: {sheet_type(types_raw)}")
    sh_types = Sheet(types_raw)
    house_types = []
    for i in range(sh_types.row_count):
        tid = as_str(sh_types.cell(i, "HouseTypeID"))
        if not tid:
            continue
        limits = parse_tag_limits(as_str(sh_types.cell(i, "Housing Tag Limits")))
        tier_num = i + 1
        cost_cents = as_int(sh_types.cell(i, "Cost"))
        upkeep_cents = max(100, cost_cents // 100)
        house_types.append({
            "id": tid,
            "tier": tier_num,
            "costCents": cost_cents,
            "upkeepCents": upkeep_cents,
            "recallCooldownMinutes": as_int(sh_types.cell(i, "Fast Travel Cooldown Time (Minutes)")),
            "requiredStanding": as_int(sh_types.cell(i, "Territory Standing Required Level")),
            "maxItems": as_int(sh_types.cell(i, "Max Number Total Housing Items (Without Perks)")),
            "maxTrophies": limits.get("LimiterTrophyBuff", 5),
            "maxStorageChests": limits.get("LimiterStorage", min(tier_num, 4)),
            "localizationTag": as_str(sh_types.cell(i, "Localization Tag")),
        })

    # 2. Housing items (standard + MTX)
    items = []
    seen_ids: set[str] = set()
    trophy_count = 0
    storage_count = 0

    for sheet_rel in HOUSING_ITEMS_SHEETS:
        full_path = f"{TABLES_FOLDER}{sheet_rel}"
        raw = src.read(full_path)
        if raw is None:
            raise Failure(f"missing datasheet: {full_path}")
        sh = Sheet(raw)
        cols = [c[0] if isinstance(c, tuple) else c for c in sh.columns]
        col_set = set(cols)

        def cell(r: int, name: str):
            return sh.cell(r, name) if name in col_set else ""

        for i in range(sh.row_count):
            hid = as_str(cell(i, "HouseItemID"))
            if not hid or hid == "DEFAULTS":
                continue
            if as_int(cell(i, "ExcludeFromGame")) != 0:
                continue
            low = hid.lower()
            if low in seen_ids:
                continue
            seen_ids.add(low)

            tags = parse_housing_tags(as_str(cell(i, "HousingTags")))
            status_effect = as_str(cell(i, "HousingStatusEffect"))
            storage_bonus = as_int(cell(i, "StorageBonus"))
            is_trophy = bool(status_effect) or ("LimiterTrophyBuff" in tags) or ("IsTrophyBuff" in tags)
            trophy_group = ""
            if is_trophy:
                for t in tags:
                    if t.endswith(TROPHY_GROUP_SUFFIX) and t != "LimiterTrophyBuff":
                        trophy_group = t
                        break
                if not trophy_group and status_effect:
                    trophy_group = status_effect
                trophy_count += 1
            is_storage = storage_bonus > 0 or ("LimiterStorage" in tags)
            if is_storage:
                storage_count += 1

            items.append({
                "id": hid,
                "crc": lower_crc(hid),
                "tier": as_int(cell(i, "Tier")),
                "category": as_str(cell(i, "UIHousingCategory")),
                "isTrophy": is_trophy,
                "trophyGroup": trophy_group,
                "statusEffectId": status_effect,
                "isStorage": is_storage,
                "storageBonus": storage_bonus,
                "isMtx": "mtx/" in sheet_rel,
            })

    # 3. Physical settlement house-door plots across Aeternum (Phase 4B)
    plots = extract_settlement_plots(src)

    return {
        "format": 1,
        "houseTypes": house_types,
        "counts": {
            "houseTypes": len(house_types),
            "items": len(items),
            "trophies": trophy_count,
            "storageChests": storage_count,
            "plots": len(plots),
        },
        "items": items,
        "plots": plots,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Extract housing-data.json from New World pak files.")
    parser.add_argument("output", nargs="?", help="Output JSON path (default: $SOULWARDEN_GAMEDATA_DIR/housing-data.json)")
    args = parser.parse_args()

    game_dir_env = os.environ.get("SOULWARDEN_GAME_DIR")
    if not game_dir_env:
        raise Failure("SOULWARDEN_GAME_DIR is not set")
    game_dir = Path(game_dir_env)
    if args.output:
        out_path = Path(args.output)
    else:
        gd = os.environ.get("SOULWARDEN_GAMEDATA_DIR")
        if not gd:
            raise Failure("SOULWARDEN_GAMEDATA_DIR is not set and no output path was given")
        out_path = Path(gd) / OUTPUT_NAME

    doc = build(game_dir)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    c = doc["counts"]
    print(f"wrote {out_path}: {c['houseTypes']} house types, {c['items']} items ({c['trophies']} trophies, {c['storageChests']} storage chests), {c['plots']} settlement plots")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Failure as exc:
        print(f"housing.py: {exc}", file=sys.stderr)
        sys.exit(1)
