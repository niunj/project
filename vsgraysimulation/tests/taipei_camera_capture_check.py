#!/usr/bin/env python3
"""Validate matched GPU camera stages from the Taipei camera reference."""

from array import array
import argparse
import json
import math
from pathlib import Path
from statistics import median
import sys


def contents(path, typecode):
    values = array(typecode)
    values.frombytes(path.read_bytes())
    if sys.byteorder != "little":
        values.byteswap()
    return values


def require(condition, message):
    if not condition:
        raise ValueError(message)


def srgb(linear):
    linear = min(max(linear, 0), 1)
    return 12.92*linear if linear <= .0031308 else 1.055*linear**(1/2.4)-.055


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("topic_directory", type=Path)
    parser.add_argument("capture_directory", type=Path)
    args = parser.parse_args()
    capture = args.capture_directory
    report = json.loads((capture / "report.json").read_text())
    channels = {frame["id"]: frame for frame in report["channels"]}
    device_path = args.topic_directory / "taipei-g63-eoir.vequipment.json"
    specs = {spec["id"]: spec for spec in json.loads(device_path.read_text())["equipment"]}
    raw = {}
    focal = {}
    for id_, spec in specs.items():
        frame = channels[id_]
        model = spec["camera_model"]
        cam = frame["camera"]
        pixels = spec["width"] * spec["height"]
        require(frame["frames"] and frame["surface_revision"] == report["content_revision"], "missing frame or mixed geometry revision")
        require(frame["stage"] == int(spec["output"][1]) and cam["profile_id"] == model["profile_id"],
                "production stage or camera profile changed")
        duration = cam["exposure_end_ns"]-cam["exposure_start_ns"]
        require(abs(duration-spec["detector"]["integration_ms"]*1e6) <= 1, "invalid shutter window")
        if "raw_file" in cam:
            codes = contents(capture / cam["raw_file"], "H")
            require(len(codes) == pixels*cam["channels"] and max(codes) <= (1<<cam["adc_bits"])-1,
                    "invalid integer 12-bit RAW payload")
            raw[id_] = codes
        if "aperture_file" in cam:
            aperture = contents(capture / cam["aperture_file"], "f")
            require(len(aperture) == pixels*3 and max(aperture)>0 and all(map(math.isfinite, aperture)),
                    "missing same-exposure P0 radiance")
        if "srgb_file" in cam:
            image = (capture / cam["srgb_file"]).read_bytes()
            require(len(image) == pixels*3 and len(set(image))>32, "invalid sRGB payload")
            isp = model["isp"]
            black = cam["black_level_dn"]
            span = (1<<cam["adc_bits"])-1-black
            for i in range(0, pixels, 97):
                balanced = [max(0,raw[id_][3*i+c]-black)/span*isp["white_balance_rgb"][c] for c in range(3)]
                for c in range(3):
                    linear = sum(isp["color_matrix_rgb"][3*c+k]*balanced[k] for k in range(3))
                    predicted = 255*srgb(linear*isp["display_gain"])
                    require(abs(predicted-image[3*i+c]) <= 1, "P4 ISP result disagrees with co-captured RAW")
        if frame["stage"] == 2:
            samples = contents(capture / f"equipment-{id_}.bin", "f")
            require(len(samples)==pixels and max(samples)>0 and all(map(math.isfinite, samples)),
                    "P2 focal irradiance missing or invalid")
            focal[id_] = samples

    black = channels[7611]["camera"]["black_level_dn"]
    ratios = [(b-black)/(a-black) for a,b in zip(raw[7611],raw[7612])
              if 170 < a < 1600 and b < 4000]
    require(len(ratios)>1000 and abs(median(ratios)-2)<.06, "RAW failed the unsaturated double exposure check")
    focal_error = max(abs(a-b) for a,b in zip(focal[7614],focal[7615]))/max(focal[7615])
    require(focal_error < .02, "exposure integration changed static irradiance")
    print(json.dumps({"raw_double_exposure_ratio":median(ratios),"paired_samples":len(ratios),
                      "stationary_four_sample_p2_peak_normalized_error":focal_error,
                      "co_captured_isp_verified":True}, indent=2))


if __name__ == "__main__":
    main()
