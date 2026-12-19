#!/usr/bin/env python3
"""Measure matched Vulkan captures of triangle and solid voxel visibility."""

import argparse
import json
from pathlib import Path
import shlex

import numpy as np

from analyze_cloud_sampling import frames, match_sequences, percentiles, timing
from lighting_capture_io import read_pfm


def object_ids(directory):
    ids = {}
    for line in (directory / "frame.txt").read_text(encoding="utf-8").splitlines():
        if line.startswith("id "):
            _, number, name = shlex.split(line)
            ids[name] = int(number)
    return ids


def pixels(directory, width, height):
    return (
        np.fromfile(directory / "objects.u32", dtype="<u4").reshape(height, width),
        np.fromfile(directory / "depth-reverse-z.f32", dtype="<f4").reshape(height, width),
        np.fromfile(directory / "motion-rgba.f32", dtype="<f4").reshape(height, width, 4),
        read_pfm(directory / "linear-color.pfm"),
    )


def view_depth(info, depth, valid):
    height, width = depth.shape
    clip = np.array(info["clip"].split(), dtype=np.float64).reshape(4, 4, order="F")
    homogeneous = np.linalg.inv(clip)[3]
    y, x = np.nonzero(valid)
    x = (x + 0.5) * 2.0 / width - 1.0
    y = (y + 0.5) * 2.0 / height - 1.0
    return 1.0 / (homogeneous[0] * x + homogeneous[1] * y + homogeneous[2] * depth[valid] + homogeneous[3])


def compare_frame(before, after, selected):
    before_path, before_info = before
    after_path, after_info = after
    if before_info.get("layer") != after_info.get("layer"):
        raise ValueError(f"Render layers differ for {before_path} and {after_path}")
    width, height = map(int, before_info["size"].split())
    old_ids, old_depth, old_motion, old_color = pixels(before_path, width, height)
    new_ids, new_depth, new_motion, new_color = pixels(after_path, width, height)
    old_objects = object_ids(before_path)
    new_objects = object_ids(after_path)
    names = selected or sorted(old_objects.keys() | new_objects.keys())
    result = {
        "tick": int(after_info["tick"]),
        "triangle_draws_before": int(before_info["draws"]),
        "triangle_draws_after": int(after_info["draws"]),
        "solid_instances_after": int(after_info.get("solid-instances", 0)),
        "solid_pages_uploaded": int(after_info.get("solid-pages-uploaded", 0)),
        "solid_pages_reused": int(after_info.get("solid-pages-reused", 0)),
        "solid_upload_bytes": int(after_info.get("solid-upload-bytes", 0)),
        "objects": {},
    }
    for name in names:
        old = old_ids == old_objects.get(name, -1)
        new = new_ids == new_objects.get(name, -1)
        both = old & new
        union = int(np.count_nonzero(old | new))
        entry = {
            "pixels_before": int(np.count_nonzero(old)),
            "pixels_after": int(np.count_nonzero(new)),
            "silhouette_iou": float(np.count_nonzero(both)) / union if union else None,
        }
        valid_depth = both & (old_depth > 0) & (new_depth > 0)
        if np.any(valid_depth):
            old_view = view_depth(before_info, old_depth, valid_depth)
            new_view = view_depth(after_info, new_depth, valid_depth)
            entry["view_depth_error_m"] = percentiles(np.abs(old_view - new_view))
        if np.any(both):
            difference = np.linalg.norm(old_motion[both, :2] - new_motion[both, :2], axis=1)
            entry["motion_delta"] = percentiles(difference)
            entry["old_motion"] = percentiles(np.linalg.norm(old_motion[both, :2], axis=1))
            entry["new_motion"] = percentiles(np.linalg.norm(new_motion[both, :2], axis=1))
            entry["linear_rgb_mae"] = float(np.mean(np.abs(old_color[both] - new_color[both])))
        result["objects"][name] = entry
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--object", action="append", help="Object ID to assess")
    parser.add_argument("--expected-solids", type=int, help="Assert a pure solid capture with this instance count")
    args = parser.parse_args()
    baseline, candidate = frames(args.before), frames(args.after)
    match_sequences(baseline, candidate)
    pairs = [compare_frame(old, new, args.object) for old, new in zip(baseline, candidate)]
    if args.expected_solids is not None:
        for pair in pairs:
            if pair["solid_instances_after"] != args.expected_solids or pair["triangle_draws_after"]:
                raise ValueError(f"Frame at tick {pair['tick']} did not use the pure solid visibility path")
    report = {"baseline": timing(baseline), "candidate": timing(candidate), "frames": pairs}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
