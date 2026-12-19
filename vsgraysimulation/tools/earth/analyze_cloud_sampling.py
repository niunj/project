"""Compare matched Vulkan cloud and coastal flight captures."""

import argparse
import json
from pathlib import Path

import numpy as np

from lighting_capture_io import read_pfm


MATCHED_FIELDS = (
    "device", "size", "clip", "utc", "sun", "exposure", "tick", "scene-seconds",
    "content", "snapshot", "component",
)
LUMA = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def receipt(directory):
    return dict(
        line.split(" ", 1)
        for line in (directory / "frame.txt").read_text(encoding="utf-8").splitlines()
        if " " in line and not line.startswith("id ")
    )


def frames(directory):
    indexed = sorted(directory.glob("frame-*"), key=lambda path: int(path.name[6:]))
    if not indexed:
        raise ValueError(f"No captured frames in {directory}")
    return [(path, receipt(path)) for path in indexed]


def match_sequences(first, second):
    if len(first) != len(second):
        raise ValueError(f"Frame counts differ ({len(first)} and {len(second)})")
    for (path, reference), (other, comparison) in zip(first, second):
        mismatches = [key for key in MATCHED_FIELDS if reference[key] != comparison[key]]
        if mismatches:
            raise ValueError(f"{path} and {other} differ in {', '.join(mismatches)}")


def percentiles(values):
    return dict(zip(("p50", "p95"), map(float, np.percentile(values, [50, 95]))))


def timing(sequence):
    metadata = [info for _, info in sequence]
    keys = sorted({key for info in metadata for key in info if key.startswith("gpu-pass-")})
    return {
        "frames": len(sequence),
        "device": metadata[0]["device"],
        "size": metadata[0]["size"],
        "gpu-ms": percentiles([float(info["gpu-ms"]) for info in metadata]),
        "render-readback-wall-ms": percentiles([
            float(info["render-readback-wall-ms"]) for info in metadata
        ]),
        "alternating-frames": sum(info["cloud-checkerboard"] == "1" for info in metadata),
        "pass-ms": {
            key: percentiles([float(info.get(key, 0.0)) for info in metadata]) for key in keys
        },
    }


def gradient_energy(luma):
    horizontal = luma[1:-1, 2:] - luma[1:-1, :-2]
    vertical = luma[2:, 1:-1] - luma[:-2, 1:-1]
    return horizontal ** 2 + vertical ** 2


def cloud_metrics(full, alternating, edge_region=None, edge_until=None):
    match_sequences(full, alternating)
    if any(info["cloud-checkerboard"] == "1" for _, info in full):
        raise ValueError("Full-trace reference contains an alternating frame")
    if not any(info["cloud-checkerboard"] == "1" for _, info in alternating):
        raise ValueError("Alternating capture did not exercise interleaved tracing")
    errors, flicker, edge_flicker, detail_ratio = [], [], [], []
    early_flicker, regional_flicker = [], []
    if edge_region is not None:
        x, y, width, height = edge_region
        frame_width, frame_height = map(int, full[0][1]["size"].split())
        if min(x, y) < 1 or min(width, height) < 1 or x + width >= frame_width or y + height >= frame_height:
            raise ValueError("Cloud edge region must be inside the one-pixel image border")
        # Central differences cover the image interior only.
        region = np.s_[y - 1:y + height - 1, x - 1:x + width - 1]
    two_ago = previous = None
    previous_mask = None
    previous_time = 0.0
    for (reference, info), (sample, _) in zip(full, alternating):
        full_luma = read_pfm(reference / "linear-color.pfm") @ LUMA
        sampled_luma = read_pfm(sample / "linear-color.pfm") @ LUMA
        error = sampled_luma - full_luma
        errors.append(np.mean(np.abs(error)))
        reference_detail = gradient_energy(full_luma)
        mask = reference_detail >= np.quantile(reference_detail, 0.75)
        reference_energy = np.sum(reference_detail[mask])
        if two_ago is not None:
            # Subtract the reference's actual motion before measuring the
            # frame-to-frame oscillation introduced by sampling.
            oscillation = np.abs(error - 2.0 * previous + two_ago)
            flicker.append(np.mean(oscillation))
            interior = oscillation[1:-1, 1:-1]
            in_time_window = edge_until is None or previous_time <= edge_until
            if np.any(previous_mask):
                edge_error = np.mean(interior[previous_mask])
                edge_flicker.append(edge_error)
                if edge_until is not None and in_time_window:
                    early_flicker.append(edge_error)
            if edge_region is not None and in_time_window:
                visible_edge = previous_mask[region]
                if np.any(visible_edge):
                    regional_flicker.append(np.mean(interior[region][visible_edge]))
        two_ago, previous = previous, error
        previous_mask = mask
        previous_time = float(info["scene-seconds"])
        if reference_energy > 0:
            estimated_detail = gradient_energy(sampled_luma)
            detail_ratio.append(np.sqrt(np.sum(estimated_detail[mask]) / reference_energy))
    report = {
        "full": timing(full),
        "alternating": timing(alternating),
        "mean-absolute-linear-luma-error": percentiles(errors),
        "sampling-error-second-difference": percentiles(flicker),
        "sampling-error-second-difference-on-reference-edges": percentiles(edge_flicker),
        "rms-gradient-ratio-on-reference-edges": percentiles(detail_ratio),
    }
    if regional_flicker:
        report["sampling-error-second-difference-on-region-edges"] = percentiles(regional_flicker)
        report["region-oscillation-samples"] = len(regional_flicker)
    if early_flicker:
        report["sampling-error-second-difference-on-early-edges"] = percentiles(early_flicker)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("current", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--edge-region", nargs=4, type=int, metavar=("X", "Y", "WIDTH", "HEIGHT"))
    parser.add_argument("--edge-until", type=float, help="Last simulation time of the edge region, in seconds")
    args = parser.parse_args()
    before_full = frames(args.baseline / "full")
    after_full = frames(args.current / "full")
    before_combined = frames(args.baseline / "combined")
    after_combined = frames(args.current / "combined")
    match_sequences(before_full, after_full)
    match_sequences(before_combined, after_combined)
    report = {
        "cloud-before": cloud_metrics(
            before_full, frames(args.baseline / "alternating"), args.edge_region, args.edge_until
        ),
        "cloud-after": cloud_metrics(
            after_full, frames(args.current / "alternating"), args.edge_region, args.edge_until
        ),
        "combined-before": timing(before_combined),
        "combined-after": timing(after_combined),
        "combined-equal-object-id-frames": sum(
            (old / "objects.u32").read_bytes() == (new / "objects.u32").read_bytes()
            for (old, _), (new, _) in zip(before_combined, after_combined)
        ),
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
