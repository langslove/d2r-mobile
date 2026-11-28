"""Add the experimental inventory tabs to a copy of an Android runtime pack."""
import argparse
from pathlib import Path
import re
import shutil
import tempfile

from inventory12x7_android import LAYOUT, PANEL, casc, entries, overlay_contract, resource

GROUPS = ("controller/console/switch", "0touch_console_switch_lay")
SPRITES = "data/hd/global/ui/controller/panel/zsbag/"
WIDGETS = ("TouchBagTab0", "TouchBagTab1", "TouchBagHi0", "TouchBagHi1", "TouchBagCount0")
PAD_LEGENDS = ("TouchBagKeyL", "TouchBagKeyR")


def add_tabs(source, reference, output):
    if output.exists():
        raise FileExistsError(output)
    shutil.copytree(source, output)
    variants = [output / "overlay"]
    variants.extend(p for p in (output / "overlay_variants").glob("*") if (p / "data/.build.config").is_file())
    for target in variants:
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            tree, result = work / "source", work / "result"
            (tree / "data").mkdir(parents=True)
            (result / "data").mkdir(parents=True)
            shutil.copy2(target / "data/.build.config", tree / "data")
            for directory in (target, output / "overlay"):
                for archive in (directory / "data").glob("*.data"):
                    dest = tree / "data" / archive.name
                    if not dest.exists():
                        shutil.copy2(archive, dest)
            # Reserve stock chunk-0 archives that are absent from the overlay.
            # Overlay archives with these names would shadow the original ROMFS.
            reserved = set()
            for number in range(1, 7):
                archive = tree / "data" / f"00-{number:08x}.data"
                if not archive.exists():
                    archive.touch()
                    reserved.add(archive.name)
            index = {row[0]: row for row in entries(tree)}
            manifest, replacements = [], {}
            for group in GROUPS:
                path = LAYOUT + group + PANEL
                original = resource(tree / "data", index[path]).decode("utf-8-sig")
                template = (reference / path).read_text(encoding="utf-8-sig")
                names = WIDGETS + PAD_LEGENDS if group.startswith("controller/") else WIDGETS
                widgets = [line.strip().rstrip(",") for line in template.splitlines()
                           if any(f'"name": "{name}"' in line for name in names)]
                assert len(widgets) == len(names) and "TouchBagTab0" not in original, path
                positions = {"TouchBagKeyL": (73, 460), "TouchBagKeyR": (426, 460)}
                for i, widget in enumerate(widgets):
                    for name, (x, y) in positions.items():
                        if f'"name": "{name}"' in widget:
                            widgets[i] = widget.replace('"x": 99999, "y": 0', f'"x": {x}, "y": {y}')
                end = re.search(r'\]\s*\}\s*,?\s*\]\s*\}\s*$', original)
                assert end, path
                before = original[:end.start()].rstrip()
                updated = before.rstrip(",") + ",\n" + ",\n".join(widgets).replace("/zsbag/Bag", "/kcharm/Bag") + "\n" + original[end.start():]
                file = work / (group.replace("/", "_") + ".json")
                file.write_text(updated, encoding="utf8")
                replacements[path] = file
                fields = [""] * 11
                fields[6], fields[9] = index[path][1].hex(), path
                manifest.append("|".join(fields))
            for name in ("bagtab0", "bagtab1", "bagtabhi0", "bagtabhi1"):
                path = SPRITES + name + ".sprite"
                replacements["+" + path.replace("/zsbag/", "/kcharm/")] = reference / path
            (tree / "data/build_manifest.psv").write_text("\n".join(manifest), encoding="utf8")
            casc.rewrite_tvfs(tree, result, replacements, link_source=False)
            for file in (result / "data").iterdir():
                if file.name not in reserved:
                    shutil.copy2(file, target / "data" / file.name)
        fingerprint = (target / "overlay.manifest").read_text(encoding="utf8").splitlines()[0].split()[1]
        overlay_contract.write_manifest(target, fingerprint)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "reference", "output"):
        parser.add_argument(name, type=Path)
    add_tabs(**vars(parser.parse_args()))



