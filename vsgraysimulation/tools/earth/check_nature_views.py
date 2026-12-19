"""Capture fixed Kaikoura views through the native Vulkan Earth executable."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2] / "models/Terrain/Regions/kaikoura/semantic"
GRASS = dict(eye_m=[-494, 72.95169, 447.3], target_m=[-494, 71.81169, 443.5], fov_y=58)
WATER = dict(eye_m=[-140, 5, -110], target_m=[-232, 12, -75], fov_y=49)
VIEWS = {
    "landscape": (0, 0), "coast": (1, 0), "grass": (GRASS, 0),
    "evening": (1, 6.7), "wind": (GRASS, 6.7), "sundown": (WATER, 6.7),
}


def capture(args, scene, name):
    camera, hour = VIEWS[name]
    if isinstance(camera, int):
        camera = scene["viewpoints"][camera]
    wind = 8 if hour else 4
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        command = [
            args.binary.resolve(), tmp, 1280, 720, *camera["eye_m"], *camera["target_m"],
            "--fov", camera["fov_y"], "--readback", "display", "--exposure", 1,
            "--utc-date", 2026, 12, 8, "--utc-hour", hour, "--wind-speed-mps", wind,
            "--weather", "clear", "--terrain-imagery-tiers", ROOT / scene["terrain_imagery_tiers"],
            "--water-appearance", ROOT / scene["water_appearance"], "--earth-map", ROOT / scene["earth_map"],
            "--earth-patch-bounds", *scene["bounds_xz_m"], "--earth-patch-blend-m", 100,
            "--earth-visible-tiles", 120, "--earth-tile-wait-ms", 5000,
            "--estimated-shore-floor-cutoff", .85,
        ]
        if args.nature:
            command.extend(["--nature", args.nature])
        command.append(ROOT / scene["voxel"])
        proc = subprocess.run(list(map(str, command)), env=dict(os.environ, VSGRAYSIM_SYNC_IMAGERY="1"),
                              capture_output=True, text=True)
        if proc.returncode:
            raise RuntimeError((proc.stdout + proc.stderr)[-3000:])
        frame = Path(tmp) / "frame-1"
        data = {}
        for line in (frame / "frame.txt").read_text().splitlines():
            key, _, value = line.partition(" ")
            if key in {"device", "utc", "size", "exposure", "wind-speed-mps", "sun"}:
                data[key] = value
        utc = data["utc"].split()
        if (utc[:3] != ["2026", "12", "8"] or not math.isclose(float(utc[3]), hour, abs_tol=1e-5)
                or float(data["wind-speed-mps"]) != wind or float(data["exposure"]) != 1
                or data["size"] != "1280 720"):
            raise ValueError(f"Unexpected capture settings for {name}: {data}")
        dest = args.output / (name + ".png")
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", frame / "color.ppm",
                        "-frames:v", "1", dest], check=True)
        data["camera"] = camera
        data["nature"] = json.loads(args.nature.read_text()) if args.nature else "engine defaults"
        dest.with_suffix(".json").write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n")
        print(name, data["device"], dest, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--view", action="append", choices=VIEWS)
    parser.add_argument("--nature", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    scene = json.loads((ROOT / "roam.json").read_text())
    for name in args.view or VIEWS:
        capture(args, scene, name)


if __name__ == "__main__":
    main()
