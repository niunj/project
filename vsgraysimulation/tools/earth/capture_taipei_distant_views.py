"""Capture actual-distance Taipei Earth views with the native Vulkan flight runner."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--executable", type=Path, default=Path("build/lib/rendering/vsgraysim_native_view"))
    parser.add_argument("--map", type=Path, default=Path("config/earth/global-voxel.map.json"))
    parser.add_argument("--earth", type=Path, default=Path("build/native-visual-modules/scenes/atmosphere-smoke.vxdraw"))
    parser.add_argument("--aircraft", type=Path, default=Path("build/airframe-eighth/f16/snapshots/tick-0000000038.vxdraw"))
    parser.add_argument("--ship", type=Path, default=Path("build/hd-current/extra-data/deck/tick-0000000640.vxdraw"))
    parser.add_argument("--clear", action="store_true", help="use the clear preset instead of snapshot weather")
    parser.add_argument("--only", choices=("30km", "60km", "120km", "400km"))
    parser.add_argument("--telephoto", action="store_true", help="also resolve aircraft and vessel from the same eye")
    parser.add_argument("--samples", type=int, default=1, help="fixed-camera frames for GPU and readback timing")
    args = parser.parse_args()
    if args.samples < 1:
        parser.error("--samples must be positive")
    shots = [
        ("30km", args.aircraft, "aircraft", (14500, 30000, 8000, -7, 1805, 79), .30),
        ("60km", args.ship, "vessel", (18000, 60000, -14000, 0, 0, 0), .90),
        ("120km", args.earth, None, (0, 120000, 15000, 0, 0, 0), None),
        ("400km", args.earth, None, (0, 400000, 0, 0, 356000, -100000), None),
    ]
    for name, scene, obj, camera, lens in shots:
        if args.only and args.only != name:
            continue
        for fov in ([52, lens] if args.telephoto and lens else [52]):
            directory = args.output / (name + ("-clear" if args.clear else "-authored") + f"-{fov}deg")
            directory.mkdir(parents=True, exist_ok=True)
            cmd = [str(args.executable.resolve()), "--native-flight", str(directory), "1920", "1080",
                   *map(str, camera), "--fov", str(fov), "--utc-date", "2026", "9", "10",
                   "--utc-hour", "1.5", "--exposure", "1", "--warmup", "3", "--readback", "display",
                   "--planetary", "--earth-map", str(args.map.resolve()), "--earth-visible-tiles", "96"]
            if obj:
                cmd.extend(["--object", obj])
            if args.clear:
                cmd.extend(["--weather", "clear"])
            if args.samples > 1:
                route = directory / "fixed-camera.route"
                route.write_text("".join(" ".join(map(str, (i / 30, *camera))) + "\n" for i in range(args.samples)))
                cmd[cmd.index("--warmup") + 1] = "5"
                cmd.extend(["--route", str(route.resolve())])
            cmd.append(str(scene.resolve()))
            env = os.environ.copy()
            if args.samples > 1:
                env['VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS'] = '1'
            subprocess.run(cmd, check=True, env=env)
            if args.samples > 1:
                receipts = []
                for i in range(6, 6 + args.samples):
                    frame = directory / f"frame-{i}" / "frame.txt"
                    receipts.append(dict(line.split(" ", 1) for line in frame.read_text().splitlines() if " " in line))
                report = {"device": receipts[0]["device"], "samples": args.samples}
                for key in ("gpu-ms", "render-readback-wall-ms"):
                    ordered = sorted(float(r[key]) for r in receipts)
                    report[key] = {f"P{q}": ordered[math.ceil(args.samples * q / 100) - 1] for q in (95, 99)}
                # Keep paired measurements: subtracting two independent
                # percentiles cannot attribute time on any particular frame.
                worst = sorted(receipts, key=lambda r: float(r["render-readback-wall-ms"]), reverse=True)[:5]
                report["slowest-frames"] = [
                    {k: float(v) for k, v in frame.items() if k.startswith("cpu-") or k in
                     ("serial", "gpu-ms", "render-readback-wall-ms", "earth-context-tile-requests",
                      "uploaded-geometry-bytes", "uploaded-texture-bytes")}
                    for frame in worst
                ]
                (directory / "timing.json").write_text(json.dumps(report, indent=2) + "\n")
            (directory / "command.json").write_text(json.dumps(cmd, indent=2) + "\n")


if __name__ == "__main__":
    main()
