"""Fill missing display LODs using Taipei RGB children over the existing global parent.

Tile indices on disk follow TMS (y increases north). The source imagery and
DEM stay intact. All output paths are in a separate display-only catalog.
"""
from collections import defaultdict
from pathlib import Path
from tempfile import NamedTemporaryFile
import argparse

from PIL import Image


def build_overviews(root):
    pyramid = Path(root) / "global-tiles"
    source = pyramid / "rgb"
    output = pyramid / "native-rgb-overviews"
    levels = sorted(int(p.name) for p in source.iterdir() if p.name.isdigit() and p.is_dir())
    parents = defaultdict(set)
    produced = 0

    def path(folder, z, x, y):
        return folder / str(z) / str(x) / f"{y}.tif"

    def ancestor(z, x, y):
        for level in range(z - 1, -1, -1):
            scale = 1 << (z - level)
            file = path(source, level, x // scale, y // scale)
            if file.is_file():
                with Image.open(file) as image:
                    width, height = image.size
                    dx, dy = x % scale, scale - 1 - y % scale
                    box = (dx * width / scale, dy * height / scale,
                           (dx + 1) * width / scale, (dy + 1) * height / scale)
                    return image.convert("RGB").resize((256, 256), Image.Resampling.BILINEAR, box)
        raise ValueError(f"Missing global parent for {z}/{x}/{y}")

    # Walk from fine to coarse. An existing regional page is authoritative;
    # missing quadrants retain the footprint of their global ancestor.
    for z in range(max(levels), min(levels), -1):
        level = source / str(z)
        if level.is_symlink():
            break
        children = parents.pop(z, set())
        children.update((int(p.parent.name), int(p.stem)) for p in level.glob("*/*.tif"))
        for px, py in sorted({(x // 2, y // 2) for x, y in children}):
            parent_level = z - 1
            if path(source, parent_level, px, py).is_file():
                continue
            tile = ancestor(parent_level, px, py)
            for x in (2 * px, 2 * px + 1):
                for y in (2 * py, 2 * py + 1):
                    if (x, y) not in children:
                        continue
                    file = path(source, z, x, y)
                    if not file.is_file():
                        file = path(output, z, x, y)
                    with Image.open(file) as image:
                        quadrant = image.convert("RGB").resize((128, 128), Image.Resampling.BOX)
                    tile.paste(quadrant, ((x % 2) * 128, (1 - y % 2) * 128))
            destination = path(output, parent_level, px, py)
            destination.parent.mkdir(exist_ok=True, parents=True)
            with NamedTemporaryFile(dir=destination.parent, suffix=".part", delete=False) as temp:
                temporary = Path(temp.name)
            try:
                tile.save(temporary, format="TIFF", compression="tiff_deflate")
                temporary.chmod(0o644)
                temporary.replace(destination)
            finally:
                temporary.unlink(missing_ok=True)
            parents[parent_level].add((px, py))
            produced += 1
    return produced


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("taipei_root", type=Path)
    print("Generated imagery overview tiles:", build_overviews(parser.parse_args().taipei_root))
