#!/usr/bin/env python3
"""Extract Fishing Minigame data from build 22469132 pak files into fishing-data.json.

Reads:
  - fishing/javelindata_fishing_bait.datasheet
  - fishing/javelindata_fishing_water.datasheet
  - fishing/javelindata_fishing_behaviors.datasheet
  - fishing/javelindata_fishing_poles.datasheet
  - fishing/javelindata_fishing_catchables.datasheet
  - fishing/javelindata_fishing_hotspots.datasheet
  - fishing/javelindata_lootbuckets_fishing.datasheet
  - javelindata_gameevents.datasheet (FishHooked / FishCaught)

Writes GAMEDATA_DIR/fishing-data.json for soulwarden-backend (Phase 3D Fishing Minigame).
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import zlib
from pathlib import Path

from appearance_tables import Failure  # noqa: E402
from creature_data import TABLES_FOLDER, Sources  # noqa: E402
from item_catalog import Sheet, sheet_type  # noqa: E402

OUTPUT_NAME = "fishing-data.json"
WANTED = (TABLES_FOLDER,)

BAIT_SHEET = "fishing/javelindata_fishing_bait.datasheet"
WATER_SHEET = "fishing/javelindata_fishing_water.datasheet"
BEHAVIORS_SHEET = "fishing/javelindata_fishing_behaviors.datasheet"
POLES_SHEET = "fishing/javelindata_fishing_poles.datasheet"
CATCHABLES_SHEET = "fishing/javelindata_fishing_catchables.datasheet"
HOTSPOTS_SHEET = "fishing/javelindata_fishing_hotspots.datasheet"
LOOTBUCKETS_SHEET = "fishing/javelindata_lootbuckets_fishing.datasheet"
GAMEEVENTS_SHEET = "javelindata_gameevents.datasheet"


def lower_crc(text: str) -> int:
    return zlib.crc32(text.strip().lower().encode("utf-8")) & 0xFFFFFFFF


def as_str(val) -> str:
    if val in (None, False):
        return ""
    if isinstance(val, float) and val == 0.0:
        return ""
    return str(val).strip()


def as_float(val, default: float = 0.0) -> float:
    if val in ("", None, False):
        return default
    if isinstance(val, bool):
        return 1.0 if val else 0.0
    try:
        return float(val)
    except (ValueError, TypeError):
        return default


def as_int(val, default: int = 0) -> int:
    return int(round(as_float(val, float(default))))


def parse_range(raw: str, default_min: float, default_max: float) -> tuple[float, float]:
    s = as_str(raw)
    if not s:
        return (default_min, default_max)
    if "-" in s:
        parts = s.split("-", 1)
        try:
            lo = float(parts[0].strip())
            hi = float(parts[1].strip())
            return (lo, max(lo, hi))
        except ValueError:
            return (default_min, default_max)
    try:
        v = float(s)
        return (v, v)
    except ValueError:
        return (default_min, default_max)


def read_sheet(src: Sources, rel: str, expected_type: str | None = None) -> Sheet:
    path = f"{TABLES_FOLDER}{rel}"
    raw = src.read(path)
    if raw is None:
        raise Failure(f"missing datasheet: {path}")
    if expected_type is not None and sheet_type(raw) != expected_type:
        raise Failure(f"unexpected sheet type for {rel}: {sheet_type(raw)} != {expected_type}")
    return Sheet(raw)


def parse_fishing_buckets(sh: Sheet) -> dict[str, list[str]]:
    """Parse LootBucketData columns (LootBucket{k} header in row 0, Item{k} across all rows)."""
    buckets: dict[str, list[str]] = {}
    k = 1
    while f"LootBucket{k}" in sh.columns and f"Item{k}" in sh.columns:
        bcol = f"LootBucket{k}"
        icol = f"Item{k}"
        current_bucket = ""
        for r in range(sh.row_count):
            bname = as_str(sh.cell(r, bcol))
            if bname:
                current_bucket = bname
            item_id = as_str(sh.cell(r, icol))
            if current_bucket and item_id:
                lst = buckets.setdefault(current_bucket, [])
                if item_id not in lst:
                    lst.append(item_id)
        k += 1
    return buckets


def infer_bait_category(bait_id: str, water_tags: list[str]) -> str:
    low = bait_id.lower()
    if "seaweed" in low or ("fresh" in [t.lower() for t in water_tags] and "salt" in [t.lower() for t in water_tags]):
        return "SEAWEED"
    if any(t.lower() == "salt" for t in water_tags) or "salt" in low:
        return "SALT WATER"
    return "FRESH WATER"


def build(game_dir: Path) -> dict:
    src = Sources(game_dir / "assets", WANTED)

    # 1. Baits
    sh_bait = read_sheet(src, BAIT_SHEET, "FishingBaitData")
    baits = []
    for r in range(sh_bait.row_count):
        bid = as_str(sh_bait.cell(r, "Id"))
        if not bid:
            continue
        tags = [t.strip() for t in as_str(sh_bait.cell(r, "RequiredWaterTags")).split(",") if t.strip()]
        baits.append({
            "id": bid,
            "crc": lower_crc(bid),
            "category": infer_bait_category(bid, tags),
            "requiredWaterTags": tags,
            "rarityModifier": as_float(sh_bait.cell(r, "FishRarityRollModifier")),
            "sizeModifier": as_float(sh_bait.cell(r, "FishSizeRollModifier")),
            "nibbleTimeMultiplier": as_float(sh_bait.cell(r, "TimeToNibbleSecondsMultiplier"), 1.0),
        })

    # 2. Water types
    sh_water = read_sheet(src, WATER_SHEET, "FishingWaterData")
    water_types = []
    for r in range(sh_water.row_count):
        wid = as_str(sh_water.cell(r, "Id"))
        if not wid:
            continue
        n_lo, n_hi = parse_range(sh_water.cell(r, "TimeToNibbleSecondsRange"), 10.0, 20.0)
        b_lo, b_hi = parse_range(sh_water.cell(r, "TimeToBiteSecondsRange"), 1.0, 1.5)
        is_salt = "salt" in wid.lower()
        depth = "DEEP" if "deep" in wid.lower() else ("VERY_SHALLOW" if "veryshallow" in wid.lower() else "SHALLOW")
        water_types.append({
            "id": wid,
            "crc": lower_crc(wid),
            "isSaltwater": is_salt,
            "depth": depth,
            "nibbleMinSec": n_lo,
            "nibbleMaxSec": n_hi,
            "biteMinSec": b_lo,
            "biteMaxSec": b_hi,
        })

    # 3. Fish behaviors
    sh_beh = read_sheet(src, BEHAVIORS_SHEET, "FishingBehaviorsData")
    behaviors = []
    for r in range(sh_beh.row_count):
        bid = as_str(sh_beh.cell(r, "Id"))
        if not bid:
            continue
        behaviors.append({
            "id": bid,
            "crc": lower_crc(bid),
            "pattern": as_int(sh_beh.cell(r, "FishBehaviorPattern")),
            "localizationKey": as_str(sh_beh.cell(r, "FishBehaviorLocalizationKey")),
        })

    # 4. Fishing poles
    sh_poles = read_sheet(src, POLES_SHEET, "FishingPolesData")
    poles = []
    for r in range(sh_poles.row_count):
        pid = as_str(sh_poles.cell(r, "Id"))
        if not pid:
            continue
        c_lo, c_hi = parse_range(sh_poles.cell(r, "CastDistanceRange"), 5.0, 12.0)
        poles.append({
            "id": pid,
            "crc": lower_crc(pid),
            "castMinMeters": c_lo,
            "castMaxMeters": c_hi,
            "rarityModifier": as_float(sh_poles.cell(r, "FishRarityRollModifier")),
            "sizeModifier": as_float(sh_poles.cell(r, "FishSizeRollModifier")),
            "reelTimeSeconds": as_float(sh_poles.cell(r, "FishReelTimeSeconds"), 8.0),
            "tensionGainPerSec": as_float(sh_poles.cell(r, "LineTensionGainPerSecond"), 12.5),
            "tensionRecoverPerSec": as_float(sh_poles.cell(r, "LineTensionRecoverPerSecond"), 27.5),
        })

    # 5. Fishing loot buckets -> map each fish ID to water tag (Fresh / Salt) and rarity tier
    sh_lb = read_sheet(src, LOOTBUCKETS_SHEET, "LootBucketData")
    buckets = parse_fishing_buckets(sh_lb)
    # Build water/rarity metadata per catchable ID (lowercase key)
    fish_water: dict[str, set[str]] = {}
    fish_rarity: dict[str, str] = {}
    bucket_rarity_map = [
        ("Ultra", "legendary"),
        ("Rare", "rare"),
        ("Uncommon", "uncommon"),
        ("Common", "common"),
    ]
    for bname, item_ids in buckets.items():
        low_b = bname.lower()
        wtags = set()
        if "fresh" in low_b:
            wtags.add("Fresh")
        if "salt" in low_b:
            wtags.add("Salt")
        if "random" in low_b or (not wtags and "nonfish" in low_b):
            wtags.update(("Fresh", "Salt"))
        rarity = "common"
        for kw, rname in bucket_rarity_map:
            if kw.lower() in low_b:
                rarity = rname
                break
        for iid in item_ids:
            k = iid.lower()
            fish_water.setdefault(k, set()).update(wtags)
            fish_rarity.setdefault(k, rarity)

    # 6. Catchables
    sh_catch = read_sheet(src, CATCHABLES_SHEET, "FishingCatchablesData")
    catchables = []
    for r in range(sh_catch.row_count):
        cid = as_str(sh_catch.cell(r, "Id"))
        if not cid:
            continue
        w_lo, w_hi = parse_range(sh_catch.cell(r, "FishWeightRange"), 1.0, 5.0)
        l_lo, l_hi = parse_range(sh_catch.cell(r, "FishLengthRange"), 8.0, 16.0)
        beh_list = [b.strip() for b in as_str(sh_catch.cell(r, "FishBehaviors")).split(",") if b.strip()]
        wtags = sorted(fish_water.get(cid.lower(), set()))
        if not wtags:
            # Infer from well-known saltwater/freshwater species names if not explicitly listed in lootbuckets_fishing
            low_c = cid.lower()
            if any(k in low_c for k in ("bluefish", "cod", "halibut", "mackerel", "oyster", "clam", "flounder", "swordfish", "shark", "stingray", "squid", "electric", "barracuda", "grouper", "snapper", "tuna")):
                wtags = ["Salt"]
            elif any(k in low_c for k in ("bass", "perch", "trout", "catfish", "pike", "paddlefish", "tadpole", "frog", "snail", "piranha", "salmon", "sturgeon", "sculpin")):
                wtags = ["Fresh"]
            else:
                wtags = ["Fresh", "Salt"]
        rarity = fish_rarity.get(cid.lower(), "")
        if not rarity:
            if cid.endswith("T5"):
                rarity = "legendary"
            elif cid.endswith("T3") or cid.endswith("T4"):
                rarity = "rare"
            elif cid.endswith("T2"):
                rarity = "uncommon"
            else:
                rarity = "common"
        catchables.append({
            "id": cid,
            "crc": lower_crc(cid),
            "size": as_str(sh_catch.cell(r, "FishSize")) or "Medium",
            "rarity": rarity,
            "waterTags": wtags,
            "weightMinLbs": w_lo,
            "weightMaxLbs": w_hi,
            "lengthMinIn": l_lo,
            "lengthMaxIn": l_hi,
            "fishingXp": as_int(sh_catch.cell(r, "FishingXp"), 100),
            "behaviors": beh_list or ["Lazy"],
            "tensionMultiplier": as_float(sh_catch.cell(r, "LineTensionGainPerSecondMultiplier"), 1.0),
        })

    # 7. Hotspots
    sh_hs = read_sheet(src, HOTSPOTS_SHEET, "FishingHotspotsData")
    hotspots = []
    for r in range(sh_hs.row_count):
        hid = as_str(sh_hs.cell(r, "Id"))
        if not hid:
            continue
        n_lo, n_hi = parse_range(sh_hs.cell(r, "TimeToNibbleSecondsRange"), 3.0, 6.0)
        b_lo, b_hi = parse_range(sh_hs.cell(r, "TimeToBiteSecondsRange"), 1.0, 1.5)
        hotspots.append({
            "id": hid,
            "crc": lower_crc(hid),
            "displayName": as_str(sh_hs.cell(r, "DisplayName")),
            "requiredLevel": as_int(sh_hs.cell(r, "RequiredLevel")),
            "rarityModifier": as_float(sh_hs.cell(r, "FishRarityRollModifier")),
            "sizeModifier": as_float(sh_hs.cell(r, "FishSizeRollModifier")),
            "lootTag": as_str(sh_hs.cell(r, "LootTag")),
            "nibbleMinSec": n_lo,
            "nibbleMaxSec": n_hi,
            "biteMinSec": b_lo,
            "biteMaxSec": b_hi,
        })

    # 8. Fishing game events (FishHooked / FishCaught)
    sh_ge = read_sheet(src, GAMEEVENTS_SHEET)
    rewards = {
        "hookFishingXp": 20,
        "hookCharacterXp": 5,
        "catchFishingXpBase": 20,
        "catchCharacterXpBase": 80,
        "catchTerritoryStandingBase": 75,
    }
    for r in range(sh_ge.row_count):
        eid = as_str(sh_ge.cell(r, "EventID"))
        if eid == "FishHooked":
            rewards["hookEventFishingXp"] = as_int(sh_ge.cell(r, "CategoricalProgressionReward"), 10)
            rewards["hookEventCharacterXp"] = as_int(sh_ge.cell(r, "UniversalExpAmount"), 5)
        elif eid == "FishCaught":
            rewards["catchEventFishingXp"] = as_int(sh_ge.cell(r, "CategoricalProgressionReward"), 1)
            rewards["catchEventCharacterXp"] = as_int(sh_ge.cell(r, "UniversalExpAmount"), 20)
            rewards["catchEventTerritoryStanding"] = as_int(sh_ge.cell(r, "TerritoryStanding"), 5)

    fresh_count = sum(1 for c in catchables if "Fresh" in c["waterTags"])
    salt_count = sum(1 for c in catchables if "Salt" in c["waterTags"])

    return {
        "format": 1,
        "counts": {
            "baits": len(baits),
            "waterTypes": len(water_types),
            "behaviors": len(behaviors),
            "poles": len(poles),
            "catchables": len(catchables),
            "freshCatchables": fresh_count,
            "saltCatchables": salt_count,
            "hotspots": len(hotspots),
        },
        "rewards": rewards,
        "baits": baits,
        "waterTypes": water_types,
        "behaviors": behaviors,
        "poles": poles,
        "catchables": catchables,
        "hotspots": hotspots,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Extract fishing-data.json from New World pak files.")
    parser.add_argument("--game-dir", default=os.environ.get("SOULWARDEN_GAME_DIR", ""), help="Game client directory")
    parser.add_argument(
        "--out-dir",
        default=os.environ.get("SOULWARDEN_GAMEDATA_DIR", str(Path.home() / ".local/share/soulwarden/gamedata")),
        help="Output gamedata directory",
    )
    args = parser.parse_args()
    if not args.game_dir:
        raise Failure("set SOULWARDEN_GAME_DIR or pass --game-dir")
    data = build(Path(args.game_dir))
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    out_path = out_dir / OUTPUT_NAME
    tmp_path = out_path.with_suffix(".json.tmp")
    tmp_path.write_text(json.dumps(data, indent=2) + chr(10), encoding=chr(117)+chr(116)+chr(102)+chr(45)+chr(56))
    tmp_path.replace(out_path)
    print(f"wrote {out_path} ({data["counts"]})")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Failure as exc:
        print(f"fishing: {exc}", file=sys.stderr)
        raise SystemExit(1)
