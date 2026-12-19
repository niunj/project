#!/usr/bin/env python3
"""Compare the original street, rebuilt source surfaces and rebuilt voxels."""

import argparse
import json
from pathlib import Path

from compare_oblique_photogrammetry import (
    CASES, ROOT, capture, compose, file_hash, gpu_statistics, matched_samples, read_frames, read_plan,
)


# The existing triptych helper normally leaves its district column unmasked
# and accepts a globe-only archive there. Here it is the original voxel scene.
LABELS = {"district": "现有航摄体素", "original": "重建源网格 · Vulkan", "voxel": "重建体素 · Vulkan"}
LINEAR_LIGHT_FIELDS = ("sunlight", "sun-angular-radius", "sky-horizon", "sky-zenith")


def capture_view(output, plan, args, hashes):
    output.mkdir()
    plan_path = output / "capture-plan.json"
    plan_path.write_text(json.dumps(plan, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    settings, archives, stamp = read_plan(plan_path)
    route = output / "camera.route"
    pose = " ".join(map(str, (*settings["eye_m"], *settings["target_m"])))
    route.write_text("".join(f"{frame/60:.12f} {pose}\n" for frame in range(args.samples)), encoding="utf-8")

    captures = {}
    for name in CASES:
        print(f"Capturing {plan['viewpoint']} / {name}", flush=True)
        # A separately assembled reference already uses source draws for its
        # foreground. Keep voxel queries enabled for the shared city background.
        backend = "original" if name == "original" and args.reference is None else "voxel"
        folder = output / name
        capture(args.executable, backend, archives[name], folder, route, settings, stamp, args.warmup, args.size)
        captures[name] = read_frames(folder, args.samples, args.warmup, args.device, backend, args.size)
    steady = matched_samples(captures)
    for index in steady:
        baseline = captures["district"][index][1]
        for name in ("original", "voxel"):
            receipt = captures[name][index][1]
            if any(receipt.get(field) != baseline.get(field) for field in LINEAR_LIGHT_FIELDS):
                raise ValueError(f"{name} and the aerial baseline have different linear lighting inputs")
    stats = {name: gpu_statistics(frames, steady) for name, frames in captures.items()}
    selected = steady[-1]
    compose(output, captures, selected, stats, args.device, settings, args.size)
    report = {
        "capture_plan": settings,
        "archives": {name: {"file": str(path), "sha256": hashes[path]} for name, path in archives.items()},
        "reference_uses_same_archive": hashes[archives["original"]] == hashes[archives["voxel"]],
        "reference_renderer": ("Native Vulkan source-draw foreground and shared voxel surroundings"
                               if args.reference else "Native Vulkan triangle source preview"),
        "device": args.device,
        "size": args.size,
        "warmup_frames": args.warmup,
        "captured_per_case": args.samples,
        "steady_serials": [args.warmup + i + 1 for i in steady],
        "image_serial": args.warmup + selected + 1,
        "selected_receipts": {name: frames[selected][1] for name, frames in captures.items()},
        "timing": stats,
        "triptych": str(output / "triptych.png"),
    }
    (output / "comparison.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("roam_plan", type=Path, help="Existing aerial archive and matching Earth roam viewpoints")
    parser.add_argument("reconstructed", type=Path, help="Native archive with rebuilt source draws and voxels")
    parser.add_argument("output", type=Path, help="Fresh output directory for images, timings and Vulkan receipts")
    parser.add_argument("--reference", type=Path, help="Mixed source-draw foreground archive with shared voxel background")
    parser.add_argument("--device", required=True, help="Exact name of the hardware Vulkan GPU")
    parser.add_argument("--executable", type=Path, default=ROOT / "build/lib/rendering/vsgraysim_native_view")
    parser.add_argument("--viewpoint", type=int, action="append", help="Replay a numbered preset; default is 1 and 2")
    parser.add_argument("--size", type=int, nargs=2, default=(1920, 1080), metavar=("WIDTH", "HEIGHT"))
    parser.add_argument("--warmup", type=int, default=8)
    parser.add_argument("--samples", type=int, default=16)
    parser.add_argument("--credit", default="源数据 © 香港特别行政区政府地政总署 · DATA.GOV.HK")
    parser.add_argument("--labels", nargs=3, help="Column titles for baseline, source reference and native voxels")
    args = parser.parse_args()
    if any(name in args.device.lower() for name in ("llvmpipe", "lavapipe", "swiftshader", "software")):
        parser.error("--device must name a hardware Vulkan GPU")
    if not 1 <= args.warmup <= 64 or not 2 <= args.samples <= 120 or not all(1 <= n <= 4096 for n in args.size):
        parser.error("invalid warmup count, sample count or image size")
    args.size = tuple(args.size)
    try:
        roam_path = args.roam_plan.resolve(strict=True)
        roam = json.loads(roam_path.read_text(encoding="utf-8"))
        viewpoints = args.viewpoint or [1, 2]
        if len(set(viewpoints)) != len(viewpoints) or not all(1 <= index <= len(roam["viewpoints"]) for index in viewpoints):
            raise ValueError("viewpoint numbers must be unique and refer to existing presets")
        baseline = (roam_path.parent / roam["voxel"]).resolve(strict=True)
        rebuilt = args.reconstructed.resolve(strict=True)
        reference = args.reference.resolve(strict=True) if args.reference else rebuilt
        earth_map = (roam_path.parent / roam["earth_map"]).resolve(strict=True)
        args.executable = args.executable.resolve(strict=True)
        hashes = {path: file_hash(path) for path in {baseline, reference, rebuilt}}
        out = args.output.resolve()
        out.mkdir(parents=True)
        plan = {
            "bounds_xz_m": roam["bounds_xz_m"], "utc": roam["utc"], "weather": roam.get("weather", "clear"),
            "exposure": roam.get("exposure", 1.0), "earth_map": str(earth_map), "mask_earth_patch": True,
            "source_id": "mongkok-reconstructed-street", "source_credit": args.credit,
            "labels": dict(zip(CASES, args.labels)) if args.labels else LABELS,
            "district": str(baseline), "original": str(reference), "voxel": str(rebuilt),
        }
        report = {}
        for index in viewpoints:
            preset = dict(roam["viewpoints"][index - 1])
            name = preset.pop("name")
            path = out / f"view-{index}"
            report[name] = capture_view(path, dict(plan, **preset, viewpoint=name), args, hashes)
            print(path / "triptych.png", flush=True)
        (out / "comparison.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    except (KeyError, OSError, TypeError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
