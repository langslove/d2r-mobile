"""Add potion tables to an existing, complete Custom Plus Android runtime."""
import argparse
import json
import re
from pathlib import Path
import shutil
import tempfile

from inventory12x7_android import LAYOUT, PANEL, casc, entries, overlay_contract, resource
import stack_potions


def potion_badges(layout):
    anchor = re.search(r'^([ ]*)\{ "type": "TextBoxWidget", "name": "TouchBagCount0"', layout, re.M)
    if not anchor:
        raise ValueError("Missing Custom Plus inventory count widget")
    widgets = []
    for cell in range(84):
        x, y = cell % 12, cell // 12
        widgets.append(anchor[1] + json.dumps({
            "type": "TextBoxWidget", "name": f"TouchPotionQty{cell}",
            "fields": {
                "rect": {"x": 114 + x * 98, "y": 599 + y * 98 + 54,
                         "width": 92, "height": 40},
                "text": "",
                "style": {"fontColor": "$FontColorGoldYellow", "pointSize": 32,
                          "alignment": {"h": "right", "v": "center"}},
            },
        }) + ",\n")
    return layout[:anchor.start()] + "".join(widgets) + layout[anchor.start():]


def build(baseline, romfs, output):
    shutil.copytree(baseline, output)
    variants = [output / "overlay", *sorted((output / "overlay_variants").glob("*"))]
    source_hash = overlay_contract.source_fingerprint(Path(__file__).resolve().parents[2])
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        replacements, _ = stack_potions.build(romfs, work)
        tables = {path: Path(payload) for path, payload in replacements.items()}
        for variant in variants:
            data = variant / "data"
            if not (data / ".build.config").is_file():
                continue
            with tempfile.TemporaryDirectory(dir=work) as scratch:
                tree = Path(scratch) / "input"
                staged = Path(scratch) / "output"
                (staged / "data").mkdir(parents=True)
                shutil.copytree(data, tree / "data")
                if variant != variants[0]:
                    for archive in (output / "overlay" / "data").glob("*.data"):
                        if not (tree / "data" / archive.name).exists():
                            shutil.copy2(archive, tree / "data" / archive.name)
                for archive in (romfs / "data").glob("00-*.data"):
                    (tree / "data" / archive.name).touch(exist_ok=True)
                before = {row[0]: row for row in entries(tree)}
                replacements = dict(tables)
                for index, group in enumerate(("controller/console/switch", "0touch_console_switch_lay")):
                    path = LAYOUT + group + PANEL
                    panel = Path(scratch) / f"inventory-{index}.json"
                    layout = resource(tree / "data", before[path]).decode("utf-8-sig")
                    panel.write_text(potion_badges(layout), encoding="utf8")
                    replacements[path] = panel
                rows = []
                for path in replacements:
                    fields = [""] * 11
                    fields[6], fields[9] = before[path][1].hex(), path
                    rows.append("|".join(fields))
                (tree / "data" / "build_manifest.psv").write_text("\n".join(rows), encoding="utf8")
                casc.rewrite_tvfs(tree, staged, replacements, link_source=False)
                for file in (staged / "data").iterdir():
                    shutil.copy2(file, tree / "data" / file.name)
                after = {row[0]: row for row in entries(tree)}
                if before.keys() != after.keys() or any(
                    before[path] != after[path] for path in before.keys() - replacements.keys()
                ):
                    raise ValueError(f"Unrelated CASC entries changed in {variant}")
                for path, payload in replacements.items():
                    if resource(tree / "data", after[path]) != Path(payload).read_bytes():
                        raise ValueError(f"Potion table mismatch in {variant} at {path}")
                for file in (staged / "data").iterdir():
                    shutil.copy2(file, data / file.name)
            overlay_contract.write_manifest(variant, source_hash)
            overlay_contract.verify_manifest(variant, source_hash)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("baseline", "romfs", "output"):
        parser.add_argument(name, type=Path)
    build(**vars(parser.parse_args()))


