"""Compare commissioned Earth/Cycles lighting layers in scene-linear RGB."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from lighting_capture_io import read_pfm, write_pfm


LAYER_NAMES = {
    "lighting-total": "Total lighting",
    "sun-direct": "Direct sun",
    "sun-visibility": "Sun visibility",
    "sky-diffuse": "Sky diffuse",
    "local-diffuse": "Local indirect diffuse",
    "environment-specular": "Environmental specular",
    "emission": "Emission",
}


def camera_sun(data):
    forward = np.asarray(data["center"]) - data["eye"]
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, data["up"])
    right /= np.linalg.norm(right)
    return np.array((right, np.cross(right, forward), -forward)) @ data["sun_direction"]


def erode(mask, steps):
    for _ in range(steps):
        inset = np.zeros_like(mask)
        inset[1:-1, 1:-1] = (mask[1:-1, 1:-1] & mask[:-2, 1:-1] & mask[2:, 1:-1]
                              & mask[1:-1, :-2] & mask[1:-1, 2:])
        mask = inset
    return mask


def errors(native, reference, mask):
    a, b = native[mask], reference[mask]
    error = np.abs(a - b)
    return {"vulkan_mean": float(a.mean()), "cycles_mean": float(b.mean()),
            "mae": float(error.mean()), "p95": float(np.quantile(error, .95)),
            "mean_bias": float((a - b).mean())}


def display(rgb, exposure, tonemap=True):
    x = np.maximum(rgb * exposure, 0)
    if tonemap:
        x = (x * (2.51*x + .03)) / (x * (2.43*x + .59) + .14)
    x = np.clip(x, 0, 1)
    rgb = np.where(x <= .0031308, 12.92*x, 1.055 * x**(1/2.4) - .055)
    return Image.fromarray((255*rgb+.5).astype(np.uint8))


def comparison_sheet(directory, native, cycles, mask, exposure, subject, layer_names):
    y, x = np.where(mask)
    bounds = (max(0, x.min()-8), max(0, y.min()-8), x.max()+9, y.max()+9)
    width = 452
    height = round((bounds[3]-bounds[1]) * width / (bounds[2]-bounds[0]))
    rows = len(layer_names)
    page = Image.new("RGB", (2*width+64, 76 + rows*(height+39)), "#111d29")
    draw = ImageDraw.Draw(page)
    large = ImageFont.truetype("DejaVuSans.ttf", 22)
    small = ImageFont.truetype("DejaVuSans.ttf", 15)
    draw.text((20, 16), f"{subject}  |  Shared HDR sky & exposure", font=large, fill="#eaf5ff")
    draw.text((20, 48), "Vulkan on the left, Cycles on the right. Matched target pixels.",
              font=small, fill="#b4cadd")
    for row, (name, label) in enumerate(layer_names.items()):
        y0 = 76 + row*(height+39)
        draw.text((20, y0), label, font=small, fill="#eaf5ff")
        for col, layers in enumerate((native, cycles)):
            values = layers[name].copy()
            values[~mask] = (.025, .04, .062)
            image = display(values, 1 if name == "sun-visibility" else exposure, name != "sun-visibility")
            page.paste(image.crop(bounds).resize((width, height), Image.Resampling.LANCZOS),
                       (20+col*(width+16), y0+27))
    page.save(directory / "lighting-layer-comparison.png")


def analyze(directory):
    data = json.loads((directory / "reference.json").read_text())
    metadata = json.loads((directory / "cycles-lighting.json").read_text())
    exposure = data["lighting"]["exposure"]
    layer_names = LAYER_NAMES.copy()
    glass = data.get("material_blend") and (directory / "glass-transmission.pfm").is_file()
    if glass:
        layer_names.update({"glass-reflection": "Glass reflection", "glass-transmission": "Glass transmission"})
    native = {name: read_pfm(directory / f"{name}.pfm") for name in layer_names}
    cycles = {name: read_pfm(directory / f"cycles-{name}.pfm")
              for name in layer_names if name != "sun-visibility"}
    mask = erode((read_pfm(directory / "cycles-target-mask.pfm")[..., 0] > .99) &
                 (read_pfm(directory / "cycles-opaque-mask.pfm")[..., 0] > .99), 4)
    if not np.any(mask):
        raise ValueError("the shared camera has no interior target pixels")
    normals = directory / "normal.pfm"
    n = 2 * read_pfm(normals if normals.exists() else directory / "geometry-normal.pfm") - 1
    cosine = np.clip(n @ camera_sun(data), 0, 1)[..., None]
    visibility_mask = mask & (cosine[..., 0] > .05)
    lambert = read_pfm(directory / "cycles-shadow-lambert.pfm")
    cycles["sun-visibility"] = np.clip(lambert * np.pi / np.maximum(cosine, 1e-5), 0, 1)
    write_pfm(directory / "cycles-sun-visibility.pfm", cycles["sun-visibility"])
    component_sum = (native["sun-direct"] + native["sky-diffuse"] + native["local-diffuse"] +
                     native["environment-specular"] + read_pfm(directory / "other-lights.pfm") +
                     read_pfm(directory / "emission.pfm"))
    if glass:
        component_sum += native["glass-transmission"]
    closure = np.abs(component_sum[mask] - native["lighting-total"][mask])
    unoccluded = read_pfm(directory / "open-sky-diffuse.pfm")[mask]
    lighting = data["lighting"]
    fully_lit = visibility_mask & (cycles["sun-visibility"][..., 0] > .97) & (native["sun-visibility"][..., 0] > .97)
    native_shadow = visibility_mask & (native["sun-visibility"][..., 0] < .95)
    cycles_shadow = visibility_mask & (cycles["sun-visibility"][..., 0] < .95)
    shadow_union = np.count_nonzero(native_shadow | cycles_shadow)
    reference_sun = float(cycles["sun-direct"][fully_lit].mean()) if np.any(fully_lit) else 0.
    direct_ratio = float(native["sun-direct"][fully_lit].mean()) / reference_sun if reference_sun > 0. else None
    summary = {
        "target": data["object"], "utc": data["utc"], "exposure": exposure,
        "pixels": int(mask.sum()), "solar_facing_pixels": int(visibility_mask.sum()),
        "world_sky_cloud_sun_transmission": metadata["sun_cloud_transmission"],
        "scene_objects": len(lighting["geometry"]),
        "triangles": sum(part["indices"]//3 for part in lighting["geometry"]),
        "camera_eye_m": data["eye"], "camera_center_m": data["center"],
        "sun_direction": data["sun_direction"],
        "native_stable_render_readback_ms": data.get("native_render_ms", []),
        "native_closure_p95": float(np.quantile(closure, .95)),
        "native_open_sky_diffuse_mean": float(unoccluded.mean()),
        "fully_lit_direct_sun_ratio": direct_ratio,
        "sun_shadowed_pixels": {
            "vulkan": int(np.count_nonzero(native_shadow)),
            "cycles": int(np.count_nonzero(cycles_shadow)),
            "intersection_over_union": float(np.count_nonzero(native_shadow & cycles_shadow) / shadow_union)
            if shadow_union else None,
        },
        "irradiance_probes": lighting["irradiance_probes"],
        "reflection_probe": lighting["reflection_probe"],
        "layers": {name: errors(native[name], cycles[name], visibility_mask if name == "sun-visibility" else mask)
                   for name in layer_names if name != "sun-visibility" or np.any(visibility_mask)},
    }
    if glass:
        background = read_pfm(directory / "opaque-background.pfm")[mask]
        sampled_path = directory / "glass-background.pfm"
        if sampled_path.exists():
            background = read_pfm(sampled_path)[mask]
        transmitted = native["glass-transmission"][mask]
        absorbed = read_pfm(directory / "glass-absorption.pfm")[mask]
        lit = background > .01
        summary["glass_transport"] = {
            "mean_absorbed_fraction": float(absorbed.mean()),
            "mean_transmitted_fraction": float(np.mean(transmitted[lit] / background[lit])) if np.any(lit) else None,
            "peak_transmitted_radiance": float(transmitted.max()),
        }
        unit_path = directory / "cycles-unit-thin-glass-transmission.pfm"
        if unit_path.exists() and np.any(lit):
            reference = read_pfm(unit_path)[mask][lit]
            native_tint = transmitted[lit] / background[lit]
            summary["glass_transport"]["unit_illumination"] = errors(
                native_tint, reference, np.ones(len(reference), dtype=bool))
    (directory / "lighting-comparison.json").write_text(json.dumps(summary, indent=2)+"\n")
    comparison_sheet(directory, native, cycles, mask, exposure, data["object"], layer_names)
    display(native["lighting-total"], exposure).save(directory / "vulkan-matched-exposure.png")
    display(cycles["lighting-total"], exposure).save(directory / "cycles-matched-exposure.png")
    print(json.dumps(summary, indent=2))
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--max-direct-relative-error", type=float,
                        help="fail if the fully lit mean differs from Cycles by more than this fraction")
    parser.add_argument("--max-glass-reflection-relative-error", type=float,
                        help="fail if the mean glass reflection differs from Cycles by more than this fraction")
    args = parser.parse_args()
    if args.max_direct_relative_error is not None and not 0. <= args.max_direct_relative_error < 1.:
        parser.error("--max-direct-relative-error must be in [0, 1)")
    if args.max_glass_reflection_relative_error is not None and not 0. <= args.max_glass_reflection_relative_error < 1.:
        parser.error("--max-glass-reflection-relative-error must be in [0, 1)")
    report = analyze(args.capture)
    if args.max_direct_relative_error is not None:
        ratio = report["fully_lit_direct_sun_ratio"]
        if ratio is None or not np.isfinite(ratio) or abs(ratio - 1) > args.max_direct_relative_error:
            parser.exit(1, f"Direct sun relative error outside tolerance. Vulkan/Cycles={ratio}\n")
    if args.max_glass_reflection_relative_error is not None:
        reflection = report["layers"].get("glass-reflection")
        if reflection is None or reflection["cycles_mean"] <= 0.:
            parser.exit(1, "A nonzero Cycles glass reflection is required.\n")
        ratio = reflection["vulkan_mean"] / reflection["cycles_mean"]
        if not np.isfinite(ratio) or abs(ratio - 1) > args.max_glass_reflection_relative_error:
            parser.exit(1, f"Glass reflection relative error outside tolerance. Vulkan/Cycles={ratio}\n")
