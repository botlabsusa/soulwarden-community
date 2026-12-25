#!/usr/bin/env python3
"""Extract Faction & NPC currency-conversion shop data (ItemCurrencyConversionData) into shop-data.json.

Reads javelindata_itemcurrencyconversion.datasheet from the game pak files and writes
GAMEDATA_DIR/shop-data.json for soulwarden-backend (RPC 3741 OnPurchaseItemRequest).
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

OUTPUT_NAME = "shop-data.json"
SHEET_NAME = "javelindata_itemcurrencyconversion.datasheet"
WANTED = (TABLES_FOLDER,)


def lower_crc(text: str) -> int:
    return zlib.crc32(text.strip().lower().encode("utf-8")) & 0xFFFFFFFF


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


def build(game_dir: Path) -> dict:
    src = Sources(game_dir / "assets", WANTED)
    path = f"{TABLES_FOLDER}{SHEET_NAME}"
    raw = src.read(path)
    if raw is None:
        raise Failure(f"missing datasheet: {path}")
    stype = sheet_type(raw)
    if stype != "ItemCurrencyConversionData":
        raise Failure(f"unexpected sheet type for {SHEET_NAME}: {stype}")
    sh = Sheet(raw)
    cols = [c[0] if isinstance(c, tuple) else c for c in sh.columns]
    col_set = set(cols)

    def cell(row_idx: int, name: str):
        if name not in col_set:
            return ""
        return sh.cell(row_idx, name)

    rows = []
    seen_crcs: dict[int, str] = {}
    for i in range(sh.row_count):
        cid = as_str(cell(i, "ConversionID"))
        if not cid:
            continue
        crc_val = lower_crc(cid)
        if crc_val in seen_crcs:
            raise Failure(f"duplicate ConversionID CRC {crc_val:#x}: {seen_crcs[crc_val]} vs {cid}")
        seen_crcs[crc_val] = cid

        perks = []
        for pk in ("Perk1", "Perk2", "Perk3", "Perk4"):
            pv = as_str(cell(i, pk))
            if pv:
                perks.append(pv)

        qty = as_int(cell(i, "ItemQty"))
        if qty <= 0:
            qty = 1

        entry = {
            "id": cid,
            "crc": crc_val,
            "itemId": as_str(cell(i, "ItemID")),
            "itemQty": qty,
            "bought": as_int(cell(i, "Bought")) != 0,
            "displayOrder": as_int(cell(i, "DisplayOrder")),
            "progressionId": as_str(cell(i, "CategoricalProgressionId")),
            "rankCheckProgressionId": as_str(cell(i, "RankCheckCategoricalProgressionId")),
            "requiredRank": as_int(cell(i, "RequiredCategoricalProgressionRank")),
            "progressionCost": as_int(cell(i, "BuyCategoricalProgressionCost")),
            "coinCost": as_int(cell(i, "BuyCurrencyCost")),
            "progression2Id": as_str(cell(i, "BuyProgression2Id")),
            "progression2Cost": as_int(cell(i, "BuyProgression2Cost")),
            "progression3Id": as_str(cell(i, "BuyProgression3Id")),
            "progression3Cost": as_int(cell(i, "BuyProgression3Cost")),
            "currencyItemId": as_str(cell(i, "BuyCurrencyItemName")),
            "currencyItemCost": as_int(cell(i, "BuyCurrencyItemCost")),
            "cooldownSeconds": as_int(cell(i, "BuyCooldownSeconds")),
            "entitlementId": as_str(cell(i, "EntitlementId")),
            "achievementId": as_str(cell(i, "AchievementId")),
            "perks": perks,
        }
        rows.append(entry)

    return {
        "format": 1,
        "source": SHEET_NAME,
        "count": len(rows),
        "conversions": rows,
    }


def main() -> int:
    default_game = os.environ.get("SOULWARDEN_GAME_DIR", "")
    default_out = os.path.join(
        os.environ.get("SOULWARDEN_GAMEDATA_DIR", str(Path.home() / ".local/share/soulwarden/gamedata")),
        OUTPUT_NAME,
    )
    parser = argparse.ArgumentParser(description="Extract shop-data.json from New World game files.")
    parser.add_argument("--game-dir", default=default_game, help="Path to New World client root (containing assets/)")
    parser.add_argument("output", nargs="?", default=default_out, help="Output JSON path")
    args = parser.parse_args()
    if not args.game_dir:
        sys.stderr.write("faction_shop.py: pass --game-dir or set SOULWARDEN_GAME_DIR\n")
        return 1
    try:
        doc = build(Path(args.game_dir))
    except Failure as err:
        sys.stderr.write(f"faction_shop.py: {err}\n")
        return 1
    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_suffix(out.suffix + ".tmp")
    tmp.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    tmp.replace(out)
    print(f"wrote {out} ({doc['count']} conversions)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

