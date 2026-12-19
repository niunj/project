"""Reproducible dual-view ABBA test. Pass --service to capture fresh data."""
import argparse
import json
import math
import os
from pathlib import Path
from statistics import mean
import subprocess
import sys

from PIL import Image, ImageChops, ImageStat


def load(path):
    return json.loads(path.read_text())


def metrics(dirs, mode, video_path=None):
    reports = [load(d / "summary.json") for d in dirs]
    pairs = []
    for d, r in zip(dirs, reports):
        samples = load(d / "frames.json")
        assert r["mode"] == mode and len(samples) == r["frames_per_view"] == 30
        assert all(v == 0 for v in r["released"].values()), r["released"]
        assert all(len({s["frames"][i]["token"] for s in samples}) == len(samples) for i in range(2))
        if video_path:
            assert all(f["path"] == video_path for sample in samples for f in sample["frames"])
        pairs.extend(samples)
    def p95(i, name):
        xs = sorted(s["frames"][i][name] for s in pairs)
        assert all(math.isfinite(x) and x > 0 for x in xs)
        return round(xs[math.ceil(len(xs) * .95) - 1], 3)
    gpu = [sum(r["gpu_process_mib"].values()) for r in reports if r["gpu_process_mib"]]
    keys = ["gpu", "readback", "camera_ms"]
    if video_path:
        keys.append("encode_ms")
    data = dict(samples_per_view=len(pairs),
                p95_ms={name: [p95(i, name) for i in range(2)] for name in keys},
                cold_pair_mean_s=round(mean(r["first_pair_s"] for r in reports), 3),
                pairs_per_second=round(len(pairs) / sum(r["seconds"] for r in reports), 3),
                peak_rss_sum_mib=round(max(r["peak_total_rss_mib"] for r in reports), 1),
                gpu_process_snapshot_mib=gpu or None,
                peak_whole_device_mib=max(r["gpu_device_peak_mib"] for r in reports),
                cpu_core_pct=round(mean(r["cpu_core_pct"] for r in reports), 1))
    if all("cpu_ms" in sample for sample in pairs):
        data["p95_pair_cpu_ms"]=round(sorted(s["cpu_ms"] for s in pairs)[math.ceil(.95*len(pairs))-1],3)
    if mode=="shared" and all("serial" in f for s in pairs for f in s["frames"]):
        # GPU duration per distinct submission. Do not count a mirrored output twice.
        work=[{f["serial"]:f["gpu"] for f in s["frames"]} for s in pairs]
        data["shared_pairs"]=sum(len(w)==1 for w in work)
        data["p95_pair_gpu_work_ms"]=round(sorted(sum(w.values()) for w in work)[math.ceil(.95*len(work))-1],3)
    if video_path:
        data["display_readback_bytes_per_pair"] = max(sum(f["host_bytes"] for f in s["frames"]) for s in pairs)
        data["encoder_cpu_core_pct"] = round(mean(sum(r["cpu_pct"][:-1]) for r in reports), 2)
        data["cpu_ms_per_pair"] = round(sum(r["cpu_core_pct"] * r["seconds"] * 10 for r in reports) / len(pairs), 2)
        data["p95_pair_delivery_ms"] = round(sorted(max(f["camera_ms"] for f in s["frames"])
                                                   for s in pairs)[math.ceil(.95 * len(pairs)) - 1], 3)
    return data


def image_check(root, run, i, video=False, pipeline=False):
    def rgb(directory, view):
        if video:
            path = root / directory / f"camera-{view}.h264"
            raw = subprocess.check_output(["ffmpeg", "-v", "error", "-xerror", "-i", str(path),
                                           "-frames:v", "1", "-pix_fmt", "rgb24", "-f", "rawvideo", "-"])
            assert len(raw) == 1440*900*3
            return Image.frombytes("RGB", (1440, 900), raw)
        with Image.open(root / directory / f"camera-{view}.jpg") as frame:
            assert frame.size == (1440, 900)
            return frame.convert("RGB")
    before, after = ("before", "after") if pipeline else (("host", "direct") if video else ("isolated", "pair"))
    reference = rgb(before + run, i)
    def error(view):
        delta = ImageChops.difference(reference, rgb(after + run, view))
        return mean(ImageStat.Stat(delta).mean)
    same, other = error(i), error(1-i)
    matched = load(root / (before + run) / "summary.json").get("matched_cameras", False)
    assert matched == load(root / (after + run) / "summary.json").get("matched_cameras", False)
    assert same < 3 and (other < 3 if matched else same < other), (run, i, same, other)
    return dict(run=run, camera=i, rgb_mae=round(same, 4), opposite_camera_mae=round(other, 4))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--service", type=Path)
    parser.add_argument("--video", action="store_true", help="compare host NVENC with Vulkan external memory")
    parser.add_argument("--reverse-order", action="store_true",
                        help="run candidate, baseline, baseline, candidate to counter temperature drift")
    parser.add_argument("--matched-cameras", action="store_true", help="drive both clients with identical input poses")
    parser.add_argument("--baseline-service", type=Path,
                        help="compare two Vulkan-FD pipelines, each with its own sibling GPU worker")
    parser.add_argument("--merge-pipeline", nargs="+", type=Path, metavar="ABBA_DIR",
                        help="pool raw samples from completed Vulkan-FD ABBA runs with the same camera mode")
    args = parser.parse_args()
    if args.merge_pipeline:
        if args.service or args.baseline_service:
            parser.error("merge requires completed ABBA directories and no service")
        roots = [r.resolve() for r in args.merge_pipeline]
        if len(set(roots)) != len(roots) or args.root.resolve() in roots:
            parser.error("use distinct inputs and a separate output directory")
        summary = {"matched_cameras": args.matched_cameras, "replicates": len(roots)}
        for label in ("before", "after"):
            paths = [r / (label + run) for r in roots for run in "12"]
            if any(load(d / "summary.json").get("matched_cameras", False) != args.matched_cameras for d in paths):
                parser.error("cannot combine different camera modes")
            summary[label] = metrics(paths, "shared", "vulkan-fd")
        summary["revision_8_images"] = [
            dict(image_check(r, run, i, True, True), replicate=n)
            for n, r in enumerate(roots, 1) for run in "12" for i in range(2)]
        args.root.mkdir(parents=True, exist_ok=True)
        text = json.dumps(summary, indent=2)
        (args.root / "comparison.json").write_text(text + "\n")
        print(text)
        return
    pipeline = bool(args.baseline_service)
    if pipeline and not args.video:
        parser.error("--baseline-service requires --video")
    root = args.root
    if args.service:
        runs = ("host1", "direct1", "direct2", "host2") if args.video else ("isolated1", "pair1", "pair2", "isolated2")
        if pipeline:
            runs = ("before1", "after1", "after2", "before2")
        if args.reverse_order:
            runs = (runs[1], runs[0], runs[3], runs[2])
        for name in runs:
            env = os.environ.copy()
            env.pop("VERIFY_RENDER_RECOVERY", None)
            env.pop("VERIFY_MATCHED_CAMERAS", None)
            if args.matched_cameras:
                env["VERIFY_MATCHED_CAMERAS"] = "1"
            env.pop("VSGRAYSIM_ISOLATED_VIEW_GPU", None)
            env.pop("VERIFY_NVENC_IPC", None)
            env.pop("VSGRAYSIM_HOST_VIDEO", None)
            if args.video:
                env["VERIFY_NVENC_IPC"] = "1"
                if name.startswith("host"):
                    env["VSGRAYSIM_HOST_VIDEO"] = "1"
            if name.startswith("isolated"):
                env["VSGRAYSIM_ISOLATED_VIEW_GPU"] = "1"
            subprocess.run([sys.executable, Path(__file__).with_name("kaikoura_multiprocess.py"),
                            args.baseline_service if name.startswith("before") else args.service, root / name], check=True, env=env)
    if pipeline:
        summary = {label: metrics([root / (label + run) for run in "12"], "shared", "vulkan-fd")
                   for label in ("before", "after")}
    elif args.video:
        summary = dict(host=metrics([root / "host1", root / "host2"], "shared", "host"),
                       direct=metrics([root / "direct1", root / "direct2"], "shared", "vulkan-fd"))
    else:
        summary = dict(isolated=metrics([root / "isolated1", root / "isolated2"], "isolated"),
                       shared=metrics([root / "pair1", root / "pair2"], "shared"))
    summary["matched_cameras"] = load(root / ("before1" if pipeline else "host1" if args.video else "isolated1") / "summary.json").get("matched_cameras", False)
    summary["revision_8_images"] = [image_check(root, run, i, args.video, pipeline) for run in "12" for i in range(2)]
    text = json.dumps(summary, indent=2)
    (root / "comparison.json").write_text(text + "\n")
    print(text)


if __name__ == "__main__":
    main()
