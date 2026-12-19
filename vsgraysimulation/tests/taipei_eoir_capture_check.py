#!/usr/bin/env python3
"""Check raw products from the Earth Qt test for the Taipei EO/IR reference."""

from array import array
import argparse
import json
import math
from pathlib import Path
from statistics import median
import sys


def read_floats(path):
    values = array("f")
    values.frombytes(path.read_bytes())
    if sys.byteorder != "little":
        values.byteswap()
    return values


def subtract(a, b):
    return tuple(x - y for x, y in zip(a, b))


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return (a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0])


def unit(a):
    length = math.sqrt(dot(a, a))
    return tuple(value / length for value in a)


def roi(aperture, point, width, height, fov, data):
    eye = aperture["position_m"]
    forward = unit(subtract(aperture["look_at_m"], eye))
    right = unit(cross(forward, aperture["up"]))
    up = cross(right, forward)
    offset = subtract(point, eye)
    scale = width / (2 * math.tan(math.radians(fov) / 2) * dot(offset, forward))
    x = round(width * .5 + dot(right, offset) * scale)
    y = round(height * .5 - dot(up, offset) * scale)
    if not (2 <= x < width - 2 and 2 <= y < height - 2):
        raise ValueError("temperature reference is outside the probe image")
    return median(data[row*width+col] for row in range(y-2, y+3) for col in range(x-2, x+3))


def blackbody(low_um, high_um, kelvin):
    h, c, kb = 6.62607015e-34, 299792458., 1.380649e-23
    low, high = low_um * 1e-6, high_um * 1e-6
    count = 2048
    dl = (high - low) / count
    total = 0.
    for i in range(count):
        wavelength = low + (i + .5) * dl
        total += 2*h*c*c / (wavelength**5 * math.expm1(h*c / (wavelength*kb*kelvin)))
    return total * dl


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("topic_directory", type=Path)
    parser.add_argument("capture_directory", type=Path)
    args = parser.parse_args()
    directory = args.topic_directory
    profiles = json.loads((directory / "taipei-g63-eoir.vequipment.json").read_text())["equipment"]
    plates = json.loads((directory / "taipei-g63-eoir-reference.json").read_text())["reference_plates"]
    capture = args.capture_directory
    report = json.loads((capture / "report.json").read_text())
    require(len(report["channels"]) == len(profiles), "missing equipment channels")
    summary = {}
    for profile, channel in zip(profiles, report["channels"]):
        id_ = profile["id"]
        width, height = channel["width"], channel["height"]
        require(channel["id"] == id_ and channel["frames"] > 0, "missing equipment frame")
        require((width, height) == (profile["width"], profile["height"]), "wrong image size")
        require(channel["surface_revision"] == report["content_revision"], "different scene revisions")
        data = read_floats(capture / f"equipment-{id_}.bin")
        require(len(data) == width*height and all(math.isfinite(value) for value in data),
                "invalid scalar image payload")
        item = {"sim_time_s": channel["sim_time"], "min": min(data), "max": max(data)}
        if channel["stage"] == 4:
            require(0 <= item["min"] < item["max"] <= 1, "detector image has no valid dynamic range")
        elif profile.get("visible_rgb"):
            rgb = read_floats(capture / channel["rgb"]["file"])
            require(len(rgb) == 3*len(data) and all(math.isfinite(value) for value in rgb),
                    "invalid RGB product")
            luminance_delta = max(abs(scalar - (.2126*r + .7152*g + .0722*b))
                                  for scalar, r, g, b in zip(data, rgb[::3], rgb[1::3], rgb[2::3]))
            require(luminance_delta < max(1e-6, item["max"] * 3e-7), "RGB/scalar luminance mismatch")
            item["luma_max_error"] = luminance_delta
        elif profile["band"] in ("MWIR", "LWIR"):
            measured = [roi(profile["aperture"], plate["front_centre_m"], width, height, profile["fov_deg"], data)
                        for plate in plates]
            expected = [blackbody(channel["wavelength_min_um"], channel["wavelength_max_um"],
                                  plate["temperature_k"]) for plate in plates]
            residuals = [1 - value / ideal for value, ideal in zip(measured, expected)]
            # P0 includes the existing atmospheric path. Compare with a bounded
            # vacuum reference, using the individually projected plate ROIs.
            require(measured[0] < measured[1] and max(map(abs, residuals)) < .12,
                    f"temperature reference mismatch in {profile['band']}: {measured} vs {expected}")
            item.update({"plate_radiance": measured, "vacuum_planck": expected,
                         "relative_diff_from_vacuum": residuals})
        summary[id_] = item
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
