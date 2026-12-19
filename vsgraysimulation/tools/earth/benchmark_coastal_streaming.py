#!/usr/bin/env python3
"""Compare two native Earth binaries with the same coastal camera cuts and fixed UTC."""
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile


def capture(binary, output, manifest, scene, still, *, control=False, reference=False,
            delivery="default", sync_imagery=False, history_control=False, packet_control=False):
    root = manifest.parent
    views = scene["viewpoints"]
    # The second camera looks at the shore at water level. Preserve the same
    # clock and frame count when using it as a control without any cuts.
    indices = [1]*6 if still else [0, 1, 2, 3, 1, 0]
    poses = [views[i]["eye_m"] + views[i]["target_m"] for i in indices for _ in range(8)]
    if control:
        # Replace one cut by an upward view. Its entire ray bundle is above
        # the local wave envelope. Use a non-aligned extent for partial tiles.
        x, y, z = views[0]["eye_m"]
        poses[16:24] = [[x, y, z, x, y + 515, z + 70]] * 8
    utc = datetime.fromisoformat(scene["utc"]).astimezone(timezone.utc)
    output.mkdir()
    route = output/"camera.route"
    route.write_text("".join(" ".join(map(str, [32 + i/24, *p])) + "\n" for i, p in enumerate(poses)))
    (output/"weather").write_text(json.dumps([scene["weather"], scene["utc"]]))
    extent = (1919, 1079) if control else (1920, 1080)
    delivery_flags = [] if delivery == "default" else ["--" + delivery]
    command = [binary, "--native-flight", output, *extent, *poses[0], *delivery_flags, "--readback", "display",
               "--warmup", 8, "--route", route, "--fov", 53, "--exposure", scene["exposure"],
               "--weather", scene["weather"], "--utc-date", utc.year, utc.month, utc.day,
               "--utc-hour", utc.hour + utc.minute/60 + utc.second/3600,
               "--terrain-imagery-tiers", root/scene["terrain_imagery_tiers"],
               "--water-appearance", root/scene["water_appearance"], "--earth-map", root/scene["earth_map"],
               "--earth-patch-bounds", *scene["bounds_xz_m"], "--earth-patch-blend-m", scene.get("earth_patch_blend_m", 100),
               "--earth-visible-tiles", 120, "--earth-tile-wait-ms", 5000,
               "--estimated-shore-floor-cutoff", scene["estimated_shore_floor_cutoff_m"], root/scene["voxel"]]
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS="1",
               VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS="1")
    if control or sync_imagery or history_control or packet_control:
        env["VSGRAYSIM_SYNC_IMAGERY"] = "1"
    if packet_control:
        if reference:
            env["VSGRAYSIM_SCALAR_VOXEL_TRACE"] = "1"
            env.pop("VSGRAYSIM_PACKET_VOXEL_TRACE", None)
        else:
            env.pop("VSGRAYSIM_SCALAR_VOXEL_TRACE", None)
            env["VSGRAYSIM_PACKET_VOXEL_TRACE"] = "1"
    if history_control:
        if reference:
            env["VSGRAYSIM_NO_OCEAN_HISTORY"] = "1"
        else:
            env.pop("VSGRAYSIM_NO_OCEAN_HISTORY", None)
    if control:
        for key in ("VSGRAYSIM_GENERIC_SOLID_MATERIAL", "VSGRAYSIM_DIRECT_OCEAN"):
            if reference:
                env[key] = "1"
            else:
                env.pop(key, None)
    subprocess.run(list(map(str, command)), env=env, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--manifest", type=Path, default=Path("models/Terrain/Regions/kaikoura/semantic/roam.json"))
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--delivery", choices=("default", "pipeline", "serial"), default="default",
                        help="use each binary's default, or require identical explicit frame delivery modes")
    parser.add_argument("--baseline-delivery", choices=("default", "pipeline", "serial"),
                        help="override baseline only, e.g. default for a serial P7 build without --serial")
    parser.add_argument("--sync-imagery", action="store_true",
                        help="wait for matching image tiers for visual comparisons, not streaming benchmarks")
    parser.add_argument("--check-sparse", action="store_true",
                        help="also compare the candidate with its generic shader / direct ocean control")
    parser.add_argument("--check-history", action="store_true",
                        help="compare the candidate with and without temporal water reuse")
    parser.add_argument("--check-packet", action="store_true",
                        help="compare independent and subgroup primary traversal with synchronous imagery")
    parser.add_argument("--keep-views", action="store_true",
                        help="export representative first-round PNGs via ffmpeg after both captures")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    scene = json.loads(args.manifest.read_text())
    args.output.mkdir(exist_ok=True, parents=True)
    compare = Path(__file__).with_name("compare_native_streaming.py")
    modes = ["cuts", "still"]
    if args.check_sparse:
        modes.append("sparse")
    if args.check_history:
        modes.append("history")
    if args.check_packet:
        modes.append("packet")
    for mode in modes:
        samples = []
        control = mode in ("sparse", "history", "packet")
        delivery = {"before": args.delivery, "after": args.delivery}
        if not control and args.baseline_delivery:
            delivery["before"] = args.baseline_delivery
        for index in range(1 if control else args.rounds):
            with tempfile.TemporaryDirectory(prefix="coast-flight-") as temp:
                pair = [("before", args.candidate if control else args.baseline), ("after", args.candidate)]
                if index % 2:
                    pair.reverse()
                work = Path(temp)
                for name, binary in pair:
                    capture(binary.resolve(), work/name, args.manifest, scene, mode in ("still", "history"),
                            control=mode == "sparse", history_control=mode == "history",
                            reference=name == "before", delivery=delivery[name],
                            sync_imagery=args.sync_imagery, packet_control=mode == "packet")
                text = subprocess.check_output([sys.executable, compare, work/"before", work/"after",
                                                "--watch", "13", "21", "29", "37", "16", "17", "18", "24", "25", "26",
                                                "32", "33", "34", "40", "41", "42", "48", "49", "50"], text=True)
                data = json.loads(text)
                data["delivery-options"] = delivery
                data["sync-imagery"] = control or args.sync_imagery or "VSGRAYSIM_SYNC_IMAGERY" in os.environ
                if args.keep_views and not index and not control:
                    for name, _ in pair:
                        for serial in ([37] if mode == "still" else [13, 21, 37, 49]):
                            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i",
                                            work/name/f"frame-{serial}"/"color.ppm",
                                            args.output/f"{mode}-{serial}-{name}.png"], check=True)
                if mode == "packet":
                    key = "gpu-pass-trace-sparse-solid-voxels-ms"
                    if not all(data[side].get(key, {}).get("dispatches") for side in ("before", "after")):
                        raise RuntimeError("no primary voxel rays exercised")
                    print("Traversal control RGB MAE", data["mean-absolute-error"], "max error", data["max-channel-error"])
                if mode == "history":
                    if data["before"]["ocean-history-eligible"]["sum"] or not data["after"]["ocean-history-eligible"]["sum"]:
                        raise RuntimeError("water history control was not exercised")
                    print("History control RGB MAE", data["mean-absolute-error"], "max error", data["max-channel-error"])
                if mode == "sparse":
                    frames = data["after"]["frames"]
                    sky = frames["29"]
                    if not sky["ocean-indirect"] or sky["ocean-workgroups"] != 0:
                        raise RuntimeError("empty sky must submit zero ocean workgroups")
                    if not any(f["ocean-indirect"] and 0 < f["ocean-tiles-submitted"] < f["surface-tile-capacity"]
                               for f in frames.values()):
                        raise RuntimeError("no partial-water dispatch exercised")
                    if data["before"]["ocean-indirect"]["sum"]:
                        raise RuntimeError("direct ocean reference unexpectedly used indirect dispatch")
                    print("Sparse control, exact frames", data["exact-frames"], "of", data["count"],
                          "RGB MAE", data["mean-absolute-error"], "max error", data["max-channel-error"])
                if samples and data["device"] != samples[0]["device"]:
                    raise RuntimeError("device changed across rounds")
                samples.append(data)
                (args.output/f"{mode}-{index+1}.json").write_text(json.dumps(data, indent=2) + "\n")
        print(mode, samples[0]["device"], "P95 ms")
        for key in ("gpu-ms", "render-readback-wall-ms", "capture-completion-interval-ms",
                    "ocean-total-ms", "cpu-prepare-ms", "imagery-prepare-ms", "cpu-fence-wait-ms",
                    "capture-pacing-ms", "capture-prepared-to-ready-ms"):
            if not all(key in r[k] for r in samples for k in ("before", "after")):
                continue
            print(key, *(round(median(r[k][key]["p95"] for r in samples), 3) for k in ("before", "after")))


if __name__ == "__main__":
    main()
