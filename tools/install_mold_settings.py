#!/usr/bin/env python3
"""Install/restore Mold Studio settings in a local Cura 5.14.1 definition.

Standard library only. Run with an explicit path to fdmprinter.def.json.
The script makes a byte-exact backup before editing Cura's stock definition.
"""
import argparse
import json
from pathlib import Path
import sys

FIELDS = [
    ("mold_studio_enabled", "Mold Studio (experimental)", "bool", False, None),
    ("mold_studio_parts", "Mold Studio: pieces", "int", 2, None),
    ("mold_studio_split_gap", "Mold Studio: seam clearance", "float", 0.5, "mm"),
    ("mold_studio_silicone_gap", "Mold Studio: silicone clearance", "float", 0.0, "mm"),
    ("mold_studio_tab_extension", "Mold Studio: binder ear projection", "float", 8.0, "mm"),
    ("mold_studio_tab_width", "Mold Studio: binder ear width", "float", 12.0, "mm"),
    ("mold_studio_tab_levels", "Mold Studio: fastening heights", "int", 2, None),
    ("mold_studio_inlet_diameter", "Mold Studio: upper inlet diameter", "float", 12.0, "mm"),
    ("mold_studio_vent_diameter", "Mold Studio: side vent diameter", "float", 2.0, "mm"),
    ("mold_studio_vents", "Mold Studio: add side vents", "bool", True, None),
]

def patch(definition):
    if "settings" not in definition:
        raise ValueError("Not a Cura printer definition")
    children = definition["settings"]["blackmagic"]["children"]
    if "mold_enabled" not in children:
        raise ValueError("This definition has no stock Mold settings")
    for key, label, typ, value, unit in FIELDS:
        item = {
            "label": label,
            "description": "Experimental Mold Studio slicer geometry parameter.",
            "type": typ,
            "default_value": value,
            "settable_per_mesh": True,
            "enabled": "mold_enabled" if key == "mold_studio_enabled" else "mold_enabled and mold_studio_enabled",
        }
        if unit:
            item["unit"] = unit
        if typ in ("int", "float"):
            item["minimum_value"] = "1" if key == "mold_studio_parts" else "0"
        if key == "mold_studio_parts":
            item["maximum_value"] = "4"
        children[key] = item
    return definition

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("definition", type=Path, help="Full path to fdmprinter.def.json")
    ap.add_argument("--restore", action="store_true", help="Restore the original file")
    args = ap.parse_args()
    path = args.definition.resolve()
    if path.name != "fdmprinter.def.json" or not path.is_file():
        ap.error("Specify an existing fdmprinter.def.json file")
    backup = path.with_name(path.name + ".mold-studio-original.bak")
    if args.restore:
        if not backup.exists():
            ap.error("No backup found; refusing to modify the file")
        path.write_bytes(backup.read_bytes())
        print("Original definition restored:", path)
        return
    original = path.read_bytes()
    document = json.loads(original.decode("utf-8-sig"))
    patch(document)
    if not backup.exists():
        backup.write_bytes(original)
    path.write_text(json.dumps(document, indent=4, ensure_ascii=False) + "\n", encoding="utf-8")
    print("Installed Mold Studio settings:", path)
    print("Backup preserved at:", backup)
    print("CAUTION: Use only with a compatible modified CuraEngine and restart Cura.")

if __name__ == "__main__":
    main()
