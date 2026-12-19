#!/usr/bin/env python3
"""Compare native Earth flights with full coverage or explicit live fallback."""
import argparse
import json
from pathlib import Path

import numpy as np


METRICS = ("gpu-ms", "render-readback-wall-ms", "capture-completion-interval-ms",
           "earth-context-selection-ms",
           "gpu-pass-opaque-voxel-surfaces-and-sky-ms",
           "gpu-pass-ocean-surface-and-water-path-ms")


def capture(folder, allow_pending=False):
    rows = {}
    for path in folder.glob("frame-*/frame.txt"):
        row = dict(line.split(" ", 1) for line in path.read_text().splitlines() if " " in line)
        serial = int(row["serial"])
        if serial in rows or path.parent.name != f"frame-{serial}":
            raise ValueError(f"{path}: duplicate or mismatched frame number")
        if not allow_pending and (int(row["earth-context-tile-requests"]) or int(row.get("earth-deferred-splits",0))):
            raise ValueError(f"{path}: still waiting on visible pages")
        if int(row.get("ocean-indirect", 0)):
            tiles = int(row["ocean-tiles-submitted"])
            if not int(row["ocean-compute"]) or not 0 <= tiles <= int(row["surface-tile-capacity"]) or int(row["ocean-workgroups"]) != 4 * tiles:
                raise ValueError(f"{path}: indirect dispatch and publication coverage differ")
        if "imagery-budget-bytes" in row and int(row["imagery-selected-bytes"]) > int(row["imagery-budget-bytes"]):
            raise ValueError(f"{path}: selected colour pages exceed budget")
        if "gpu-material-tables" in row:
            tables, reused, images, instances = (int(row["gpu-" + k]) for k in
                ("material-tables", "tables-reused", "material-images", "material-instances"))
            if not 0 <= reused <= tables or images > instances or tables != (images + 15) // 16:
                raise ValueError(f"{path}: inconsistent resident material tables")
        terrain = "solid-terrain-tiles" if "solid-terrain-tiles" in row else "solid-height-tiles"
        if terrain in row:
            counts = [int(row[k]) for k in (terrain, "solid-model-tiles", "solid-mixed-tiles")]
            if min(counts) < 0 or sum(counts) != int(row["solid-tiles-submitted"]) or sum(counts) > int(row["surface-tile-capacity"]):
                raise ValueError(f"{path}: invalid deferred surface queue")
        if int(row.get("ocean-compute", 0)) and "gpu-pass-compute-ocean-radiance-ms" not in row:
            raise ValueError(f"{path}: ocean compute timing missing")
        rows[serial] = row
    serials = sorted(rows)
    route = [s for s in (folder / "camera.route").read_text().splitlines() if s.split("#")[0].strip()]
    if not rows or serials != list(range(serials[0], serials[0] + len(route))):
        raise ValueError(f"{folder}: incomplete flight or stale captures")
    return {s: rows[s] for s in serials}


def rgb(folder, serial, size):
    width, height = map(int, size.split())
    with (folder / f"frame-{serial}" / "color.ppm").open("rb") as stream:
        if (stream.readline().strip(), stream.readline().split(), stream.readline().strip()) != (
                b"P6", [str(width).encode(), str(height).encode()], b"255"):
            raise ValueError(f"{folder}: unexpected native PPM format at {serial}")
        return np.fromfile(stream, np.uint8).reshape(height, width, 3)


def timings(rows, tail, watch):
    metrics = {k: np.array([float(r[k]) for r in rows.values()]) for k in METRICS}
    for key in ("earth-geometry-build-ms", "earth-publish-wait-ms", "earth-context-io-wait-ms", "capture-writer-wait-ms", "owner-collect-wall-ms", "cpu-setup-ms", "cpu-history-ms", "capture-pacing-ms", "capture-prepared-to-ready-ms", "cpu-prepare-ms", "cpu-fence-wait-ms",
                "cpu-page-index-ms", "cpu-geometry-plan-ms", "cpu-shadow-plan-ms", "cpu-lighting-ms",
                "cpu-solid-demand-ms", "cpu-solid-trace-ms", "cpu-uploads-ms", "cpu-record-ms",
                "cpu-submit-ms", "cpu-schedule-ms", "cpu-retire-ms", "cpu-readback-ms", "imagery-prepare-ms"):
        if all(key in r for r in rows.values()):
            metrics[key] = np.array([float(r[key]) for r in rows.values()])
    bounds = "gpu-pass-bound-ocean-secondary-rays-ms"
    metrics["ocean-total-ms"] = metrics[METRICS[-1]] + np.array([float(r.get(bounds, 0)) + float(r.get("gpu-pass-compute-ocean-radiance-ms", 0))
            + float(r.get("gpu-pass-generate-ocean-spectrum-ms", 0))
            + float(r.get("gpu-pass-trace-half-ocean-reflection-ms", 0))
            + float(r.get("gpu-pass-clear-sparse-reflection-guide-ms", 0))
            + float(r.get("gpu-pass-invalidate-sparse-ocean-history-ms", 0))
            + float(r.get("gpu-pass-initialize-ocean-history-ms", 0)) for r in rows.values()])
    metrics["opaque-plus-ocean-ms"] = metrics[METRICS[-2]] + metrics["ocean-total-ms"]
    result = {}
    if all("ocean-compute" in r for r in rows.values()):
        full = issued = 0
        for row in rows.values():
            if not int(row["ocean-compute"]):
                continue
            width, height = map(int, row["size"].split())
            dense = ((width + 7) // 8) * ((height + 7) // 8)
            full += dense
            issued += int(row["ocean-workgroups"]) if int(row.get("ocean-indirect", 0)) else dense
        result["ocean-compute-workgroups"] = issued
        result["ocean-dense-workgroups"] = full
    # Report optional passes over dispatched frames only. A culled pass
    # should not shift percentiles down or hide a costly cache refresh.
    for key in (bounds, "gpu-pass-tone-map-display-color-on-GPU-ms", "gpu-pass-copy-displayed-sRGB8-color-ms",
                "gpu-pass-generate-ocean-spectrum-ms", "gpu-pass-trace-half-ocean-reflection-ms",
                "gpu-pass-clear-sparse-reflection-guide-ms", "gpu-pass-schedule-dirty-Earth-levels-ms", "gpu-pass-select-Earth-streaming-pages-ms",
                "gpu-pass-cache-voxel-solar-visibility-ms", "gpu-pass-refresh-dirty-solid-voxel-probes-ms",
                "gpu-pass-invalidate-sparse-ocean-history-ms", "gpu-pass-compute-ocean-radiance-ms", "gpu-pass-compact-opaque-and-ocean-tiles-ms", "gpu-pass-allocate-and-retire-terrain-slots-ms","gpu-pass-generate-terrain-from-DEM-ms",
                "gpu-pass-generate-changed-terrain-bricks-ms", "gpu-pass-trace-sparse-solid-voxels-ms", "gpu-pass-update-resident-Earth-quadtree-ms",
                "gpu-pass-integrate-object-space-cloud-light-transport-ms",
                "gpu-pass-refresh-dirty-virtual-shadow-pages-ms"):
        samples = [float(r[key]) for r in rows.values() if key in r]
        if samples:
            if not np.isfinite(samples).all() or min(samples) < 0:
                raise ValueError(f"invalid {key}")
            result[key] = {"dispatches": len(samples), "p95": np.percentile(samples, 95),
                           "p99": np.percentile(samples, 99), "max": max(samples)}
    for key, values in metrics.items():
        if not np.isfinite(values).all() or (values < 0).any():
            raise ValueError(f"invalid {key}")
        if key == "capture-completion-interval-ms":
            values = values[1:]  # no preceding completion for the first frame
        if len(values):
            result[key] = dict(zip(("p50", "p95", "p99", "max"), np.percentile(values, [50, 95, 99, 100])))
            if tail:
                result[key]["tail-p95"] = np.percentile(values[-tail:], 95)
    # The first frame explicitly preloads the initial cover. A zero P95
    # alone could still hide an I/O stall on an isolated camera cut.
    if "earth-context-io-wait-ms" in metrics:
        waits = metrics["earth-context-io-wait-ms"]
        result["earth-startup-io-ms"] = float(waits[0])
        result["earth-subsequent-io-waits"] = int(np.count_nonzero(waits[1:]))
        result["earth-subsequent-io-max-ms"] = float(waits[1:].max(initial=0.0))
    result["frames"] = {s: {**{k: float(rows[s][k]) for k in metrics if k in rows[s]},
                            "retries": int(rows[s]["earth-context-retries"])} for s in watch}
    for key in ("imagery-low-pages", "imagery-medium-pages", "imagery-detail-pages", "imagery-high-pages",
                "imagery-budget-bytes", "imagery-selected-bytes", "ocean-indirect", "ocean-workgroups",
                "gpu-material-tables", "gpu-tables-reused", "gpu-material-images", "gpu-material-instances",
                "solid-terrain-tiles", "imagery-pending-pages", "imagery-rebound-color-bytes", "surface-tile-capacity","solid-tiles-submitted","solid-height-tiles","solid-model-tiles","solid-mixed-tiles","earth-async-build","ocean-compute","ocean-history-eligible","ocean-tiles-submitted","surface-queue-reused",
                "opaque-order-reused","earth-levels-updated","earth-levels-classified","earth-history-hits",
                "earth-retained-groups","earth-history-bytes","gpu-projection-reuses","gpu-commands-reused","gpu-indirect-batches","gpu-counted-slots","gpu-indirect-slots","earth-gpu-groups","earth-gpu-branches","earth-gpu-resolved","earth-prepared-charts","terrain-device-pages","terrain-device-misses","terrain-device-evicted","terrain-device-resident",
                "terrain-elevation-bytes","terrain-average-bytes","terrain-request-bytes","terrain-generated-bricks", "terrain-build-input-bytes", "earth-deferred-splits",
                "earth-activated-tiles", "earth-gpu-priority-tiles", "readback-mapped",
                "uploaded-geometry-bytes", "uploaded-texture-bytes", "solid-upload-bytes",
                "cluster-upload-bytes", "spatial-upload-bytes", "shadow-triangles-submitted",
                "voxel-shadow-page-draws", "gpu-resident-lod-draws", "earth-context-direct-sea-tiles",
                "earth-context-gpu-culled", "earth-context-gpu-lod-stops", "earth-context-gpu-lod-splits", "earth-context-column-tiles", "earth-context-column-pages",
                "solid-primary-reused","material-fit-reused","material-fit-bytes", "earth-gpu-interior", "earth-gpu-retained", "earth-cover-reused", "earth-nodes-rebuilt", "terrain-texture-bytes", "terrain-texture-uploads",
                "terrain-device-mapping", "terrain-texture-evictions", "terrain-candidate-bytes", "terrain-strip-bytes",
                "terrain-cover-substitutions", "terrain-texture-reused", "terrain-texture-feedback", "terrain-projected-textures", "retired-texture-pages", "page-budget-bytes", "resident-page-bytes", "terrain-height-bricks", "geometry-budget-overflow"):
        if all(key in r for r in rows.values()):
            samples = [int(r[key]) for r in rows.values()]
            result[key] = {"sum": sum(samples), "max": max(samples)}
            for serial in watch:
                result["frames"][serial][key] = int(rows[serial][key])
    if all("earth-context-column-bytes" in r for r in rows.values()):
        result["peak-column-working-set-MiB"] = max(int(r["earth-context-column-bytes"]) for r in rows.values()) / 2**20
        result["frames-with-columns"] = sum(int(r["earth-context-column-tiles"]) > 0 for r in rows.values())
    if all("terrain-texture-capacity" in r for r in rows.values()):
        result["peak-terrain-texture-MiB"] = max(int(r["terrain-texture-capacity"]) for r in rows.values()) / 2**20
    result["frames-with-pending-pages"] = sum(int(r["earth-context-tile-requests"]) > 0 for r in rows.values())
    result["parent-fallback-frames"] = sum(int(r.get("earth-context-resident-fallbacks",0)) > 0 for r in rows.values())
    result["frames-with-deferred-splits"] = sum(int(r.get("earth-deferred-splits",0)) > 0 for r in rows.values())
    result["gpu-request-intents"] = sum(int(r.get("earth-context-gpu-requests", 0)) for r in rows.values())
    result["gpu-lod-decisions"] = sum(int(r.get("spatial-gpu-tier-requests", 0)) for r in rows.values())
    result["peak-reserved-MiB"] = max(int(r["gpu-peak-reserved-bytes"]) for r in rows.values()) / 2**20
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("--tail", type=int, default=0, help="also measure P95 of final N frames")
    parser.add_argument("--watch", type=int, nargs="*", default=[], help="renderer serial numbers")
    parser.add_argument("--allow-pending", action="store_true", help="include and count live frames with parent fallback")
    args = parser.parse_args()
    a, b = capture(args.before, args.allow_pending), capture(args.after, args.allow_pending)
    if a.keys() != b.keys() or not set(args.watch) <= a.keys() or not 0 <= args.tail < len(a):
        parser.error("check frame numbers, tail size and warmup count")
    for name in ("camera.route", "weather"):
        if (args.before / name).read_bytes() != (args.after / name).read_bytes():
            parser.error(f"mismatched {name}")
    errors = {}
    for s in a:
        for key in ("device", "size", "utc", "tick", "sun", "clip", "exposure", "host-readback-bytes"):
            if a[s][key] != b[s][key]:
                parser.error(f"frame {s}: different {key}")
        size = a[s]["size"]
        diff = np.abs(rgb(args.before, s, size).astype(np.int16) - rgb(args.after, s, size))
        errors[s] = {"mae": float(diff.mean()), "max": int(diff.max()), "fraction-over-3": float((diff > 3).mean())}
    first = a[min(a)]
    print(json.dumps({"device": first["device"], "size": first["size"], "count": len(a),
                      "tail": args.tail, "before": timings(a, args.tail, args.watch),
                      "after": timings(b, args.tail, args.watch),
                      "exact-frames": sum(e["max"] == 0 for e in errors.values()),
                      "mean-absolute-error": np.mean([e["mae"] for e in errors.values()]),
                      "max-channel-error": max(e["max"] for e in errors.values()),
                      "per-frame-rgb": errors}, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
