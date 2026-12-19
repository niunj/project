#!/usr/bin/env python3
"""Render a matched district, source mesh and native voxel comparison."""

import argparse
from datetime import datetime
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
import shlex
import statistics
import struct
import subprocess

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[2]
CASES = ("district", "original", "voxel")
DEFAULT_SIZE = (1920, 1080)
ARCHIVE_HEADER = struct.Struct("<8sQQQd4d")
MATCHED_FIELDS = (
    "device", "serial", "size", "clip", "utc", "scene-seconds", "exposure", "component", "layer",
    "sun", "moon", "rain-mm-hour", "snow-mm-hour", "wind-speed-mps", "visibility-m", "cloud-cover",
    "cloud-base-m", "cloud-top-m", "overcast", "surface-wetness", "snow-cover",
    "lightning-activity", "lightning-radiance", "solar-irradiance-scale", "planetary-blend",
)
UPLOAD_FIELDS = ("uploaded-geometry-bytes", "uploaded-texture-bytes", "solid-upload-bytes")
CHANGE_FIELDS = (*UPLOAD_FIELDS, "pending-geometry-promotions",
                 "earth-context-tile-requests", "earth-context-resident-fallbacks")


def coordinates(values, count, field):
    if not isinstance(values, list) or len(values) != count or not all(
            type(value) in (int, float) and math.isfinite(value) for value in values):
        raise ValueError(f"{field} must contain {count} finite numbers")
    return tuple(values)


def archive_anchor(path):
    with path.open("rb") as stream:
        header = stream.read(ARCHIVE_HEADER.size)
    if len(header) != ARCHIVE_HEADER.size:
        raise ValueError(f"Truncated native archive {path}")
    signature, _, _, _, _, *anchor = ARCHIVE_HEADER.unpack(header)
    if not re.fullmatch(rb"VXDRAW(?:0[1-9]|1[01])", signature) or not all(map(math.isfinite, anchor)):
        raise ValueError(f"Unsupported native archive {path}")
    return tuple(anchor)


def read_plan(path):
    plan = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(plan, dict):
        raise ValueError("The capture plan must be a JSON object")
    west, north, east, south = coordinates(plan["bounds_xz_m"], 4, "bounds_xz_m")
    dimensions = east-west, south-north
    if min(dimensions) <= 0 or not all(map(math.isfinite, dimensions)):
        raise ValueError("bounds_xz_m must describe one patch as west, north, east, south")
    eye = coordinates(plan["eye_m"], 3, "eye_m")
    target = coordinates(plan["target_m"], 3, "target_m")
    if eye == target or not (west <= target[0] <= east and north <= target[2] <= south):
        raise ValueError("The camera must look at a location inside the comparison patch")
    utc = plan["utc"]
    if not isinstance(utc, str) or not utc.endswith("Z"):
        raise ValueError("utc must be an ISO 8601 time ending in Z")
    stamp = datetime.fromisoformat(utc[:-1] + "+00:00")
    if stamp.tzinfo is None:
        raise ValueError("utc must include a time of day")
    fov = float(plan.get("fov_y", 50))
    exposure = float(plan.get("exposure", 1))
    if not (.25 <= fov <= 165 and math.isfinite(exposure) and exposure > 0):
        raise ValueError("Invalid field of view or exposure")
    source_id = plan["source_id"]
    if not isinstance(source_id, str) or not source_id.strip():
        raise ValueError("source_id must name the common source of original and voxel views")
    source_credit = plan.get("source_credit", source_id)
    if not isinstance(source_credit, str) or not source_credit.strip() or "\n" in source_credit:
        raise ValueError("source_credit must be a single line suitable for the comparison image")
    labels = plan.get("labels", {})
    source_objects = plan.get("source_objects", {})
    if not isinstance(labels, dict) or not isinstance(source_objects, dict):
        raise ValueError("labels and source_objects must be JSON objects")
    for name, label in labels.items():
        if name not in CASES or not isinstance(label, str) or not label.strip() or "\n" in label:
            raise ValueError("labels must provide single-line names for district, original or voxel")
    for name, identifiers in source_objects.items():
        if name not in ("original", "voxel") or not isinstance(identifiers, list) or not all(
                isinstance(identifier, str) and identifier for identifier in identifiers):
            raise ValueError("source_objects must provide object ID lists for original or voxel")
    archives = {name: (path.parent / plan[name]).resolve(strict=True) for name in CASES}
    if archives["district"] in (archives["original"], archives["voxel"]):
        raise ValueError("The current district needs its own separate capture archive")
    anchor = archive_anchor(archives["district"])
    for name in CASES[1:]:
        if any(not math.isclose(reference, sample, rel_tol=0., abs_tol=1e-9)
               for reference, sample in zip(anchor, archive_anchor(archives[name]))):
            raise ValueError(f"{name} is in a different geodetic chart")
    for field in ("earth_map", "source_file"):
        if plan.get(field):
            plan[field] = str((path.parent / plan[field]).resolve(strict=True))
    mask_patch = plan.get("mask_earth_patch", False)
    if not isinstance(mask_patch, bool) or (mask_patch and not plan.get("earth_map")):
        raise ValueError("mask_earth_patch must be a boolean and requires earth_map when enabled")
    plan.update(eye_m=eye, target_m=target, fov_y=fov, exposure=exposure, dimensions_m=dimensions,
                source_credit=source_credit,
                weather=plan.get("weather", "clear"), anchor=anchor)
    return plan, archives, stamp


def capture(executable, name, archive, output, route, plan, stamp, warmup, size):
    hour = (stamp.hour*3600 + stamp.minute*60 + stamp.second + stamp.microsecond/1e6)/3600
    command = [executable, "--native-flight", output, *size, *plan["eye_m"], *plan["target_m"],
               "--component", "combined", "--utc-date", stamp.year, stamp.month, stamp.day,
               "--utc-hour", hour, "--weather", plan["weather"], "--fov", plan["fov_y"],
               "--exposure", plan["exposure"], "--warmup", warmup, "--readback", "display",
               "--route", route]
    if plan.get("earth_map"):
        command += ["--earth-map", plan["earth_map"]]
        if name != "district" and plan.get("mask_earth_patch"):
            command += ["--earth-patch-bounds", *plan["bounds_xz_m"]]
    if name == "original":
        command.append("--triangle-primary")
    command.append(archive)
    output.mkdir()
    env = dict(os.environ, VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS="1")
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    with (output / "capture.log").open("wb") as log:
        result = subprocess.run(list(map(str, command)), cwd=ROOT, env=env,
                                stdout=log, stderr=subprocess.STDOUT, check=False)
    if result.returncode:
        raise ValueError(f"{name} capture exited with status {result.returncode}. See {output / 'capture.log'}")


def read_frames(directory, samples, warmup, device, name, size, source_objects=()):
    frames = []
    for offset in range(samples):
        serial = warmup + offset + 1
        path = directory / f"frame-{serial}"
        lines = (path / "frame.txt").read_text(encoding="utf-8").splitlines()
        info = dict(line.split(" ", 1) for line in lines if " " in line and not line.startswith("id "))
        if (info["device"] != device or info["size"] != f"{size[0]} {size[1]}"
                or int(info["serial"]) != serial or info["gpu-display-conversion"] != "1"):
            raise ValueError(f"{path} did not use the requested GPU, resolution or display capture")
        solids, draws = int(info["solid-instances"]), int(info["draws"])
        if name == "original" and (not draws or solids):
            raise ValueError(f"{path} did not use the triangle reference path")
        if name == "voxel" and (not solids or int(info["solid-surface-fallback-objects"])):
            raise ValueError(f"{path} did not use the complete native voxel path")
        if source_objects:
            objects = {shlex.split(line)[2] for line in lines if line.startswith("id ")}
            missing = set(source_objects) - objects
            if missing:
                raise ValueError(f"{path} is missing submitted source objects: {', '.join(sorted(missing))}")
        for key in ("gpu-ms", "render-readback-wall-ms"):
            time_ms = float(info[key])
            if not math.isfinite(time_ms) or time_ms <= 0:
                raise ValueError(f"{path} has invalid {key}")
        if not (path / "color.ppm").is_file():
            raise ValueError(f"{path} has no captured image")
        frames.append((path, info))
    return frames


def matched_samples(captures):
    matching = []
    for index, triplet in enumerate(zip(*(captures[name] for name in CASES))):
        reference = triplet[0][1]
        for other, info in triplet[1:]:
            differing = [field for field in MATCHED_FIELDS if info[field] != reference[field]]
            if differing:
                raise ValueError(f"{other} differs from the district capture in {', '.join(differing)}")
        if all(not any(int(info.get(field, 0)) for field in CHANGE_FIELDS) for _, info in triplet):
            matching.append(index)
    if not matching:
        raise ValueError("No matched steady-state frames. See frame receipts for streaming and uploads")
    return matching


def gpu_statistics(frames, steady):
    result = {}
    for key in ("gpu-ms", "render-readback-wall-ms"):
        values = sorted(float(frames[index][1][key]) for index in steady)
        result[key] = {"p50": statistics.median(values), "p95": values[math.ceil(.95*len(values))-1]}
    result["peak-upload-bytes"] = {
        key: max(int(info[key]) for _, info in frames) for key in UPLOAD_FIELDS
    }
    return result


def panel_fonts():
    try:
        match = subprocess.run(["fc-match", "-f", "%{file}", "Noto Sans CJK SC:lang=zh-cn"],
                               text=True, capture_output=True, check=True).stdout
        font = Path(match)
    except (OSError, subprocess.CalledProcessError):
        font = Path()
    if font.is_file() and "cjk" in font.name.lower():
        return ImageFont.truetype(str(font), 31), ImageFont.truetype(str(font), 23), (
            "当前街区", "原始实景网格", "原生体素化实景")
    return ImageFont.truetype("DejaVuSans.ttf", 31), ImageFont.truetype("DejaVuSans.ttf", 23), (
        "Current district", "Source mesh", "Native voxel")


def compose(out, captures, selected, statistics_by_case, device, plan, size):
    width, height = size
    margin, title_height, footer = 24, 94, 80
    sheet = Image.new("RGB", (3*width + 4*margin, title_height + height + footer), "#121820")
    draw = ImageDraw.Draw(sheet)
    title, small, labels = panel_fonts()
    for column, (name, default_label) in enumerate(zip(CASES, labels)):
        label = plan.get("labels", {}).get(name, default_label)
        x = margin + column*(width + margin)
        path, _ = captures[name][selected]
        gpu = statistics_by_case[name]["gpu-ms"]
        readback = statistics_by_case[name]["render-readback-wall-ms"]
        with Image.open(path / "color.ppm") as image:
            if image.size != size:
                raise ValueError(f"{path} image size does not match the receipt")
            sheet.paste(image, (x, title_height))
            image.save(out / f"{name}.png")
        draw.text((x, 12), label, font=title, fill="#f1f4f6")
        draw.text((x, 53),
                  f"GPU P50 / P95 {gpu['p50']:.2f} / {gpu['p95']:.2f} ms"
                  f"    Render + readback P95 {readback['p95']:.2f} ms",
                  font=small, fill="#b6cbd9")
    east, south = plan["dimensions_m"]
    draw.text((margin, title_height + height + 12),
              f"{device}    {width} × {height}    {plan['utc']}    {east:g} × {south:g} m",
              font=small, fill="#b6cbd9")
    draw.text((margin, title_height + height + 44), plan["source_credit"], font=small, fill="#b6cbd9")
    sheet.save(out / "triptych.png")


def file_hash(path):
    digest = sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024*1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path, help=(
        "JSON with bounds_xz_m, eye_m, target_m, utc, source_id, district, original and voxel. "
        "Relative files are resolved next to the plan. Optional fields include weather, fov_y, "
        "exposure, earth_map, mask_earth_patch, source_file, source_credit, labels and source_objects."))
    parser.add_argument("output", type=Path, help="A fresh directory for images, Vulkan receipts and timings")
    parser.add_argument("--device", required=True, help="Exact Vulkan device name shown in frame.txt")
    parser.add_argument("--executable", type=Path, default=ROOT / "build/lib/rendering/vsgraysim_native_view")
    parser.add_argument("--size", type=int, nargs=2, default=DEFAULT_SIZE, metavar=("WIDTH", "HEIGHT"))
    parser.add_argument("--warmup", type=int, default=8)
    parser.add_argument("--samples", type=int, default=16)
    args = parser.parse_args()
    if any(word in args.device.lower() for word in ("llvmpipe", "lavapipe", "swiftshader", "software")):
        parser.error("--device must name a hardware Vulkan GPU")
    if not 1 <= args.warmup <= 64 or not 2 <= args.samples <= 120:
        parser.error("use 1–64 warmup frames and 2–120 measured frames")
    size = tuple(args.size)
    if not (1280 <= size[0] <= 4096 and 720 <= size[1] <= 4096):
        parser.error("comparison size must span 1280–4096 pixels in width and 720–4096 in height")
    try:
        plan, archives, stamp = read_plan(args.plan.resolve())
        executable = args.executable.resolve(strict=True)
        out = args.output.resolve()
        out.mkdir(parents=True, exist_ok=False)
        route = out / "camera.route"
        position = " ".join(map(str, (*plan["eye_m"], *plan["target_m"])))
        route.write_text("".join(f"{index/60:.12f} {position}\n" for index in range(args.samples)), encoding="utf-8")
        captures = {}
        for name in CASES:
            folder = out / name
            print(f"Capturing {name} on {args.device}", flush=True)
            capture(executable, name, archives[name], folder, route, plan, stamp, args.warmup, size)
            captures[name] = read_frames(folder, args.samples, args.warmup, args.device, name, size,
                                         plan.get("source_objects", {}).get(name, ()))
        steady = matched_samples(captures)
        selected = steady[-1]
        statistics_by_case = {name: gpu_statistics(captures[name], steady) for name in CASES}
        hashes = {path: file_hash(path) for path in set(archives.values())}
        common_archive = hashes[archives["original"]] == hashes[archives["voxel"]]
        report = {
            "capture_plan": plan,
            "archives": {name: {"file": str(path), "sha256": hashes[path]} for name, path in archives.items()},
            "source_identity": "Identical native archive hash" if common_archive else "Declared by the capture plan",
            "device": args.device,
            "size": size,
            "warmup_frames": args.warmup,
            "captured_per_case": args.samples,
            "steady_serials": [args.warmup + index + 1 for index in steady],
            "image_serial": args.warmup + selected + 1,
            "timing": statistics_by_case,
        }
        if plan.get("source_file"):
            report["source_sha256"] = file_hash(Path(plan["source_file"]))
        compose(out, captures, selected, statistics_by_case, args.device, plan, size)
        (out / "comparison.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(out / "triptych.png")
    except (KeyError, OSError, TypeError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
