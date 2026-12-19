#!/usr/bin/env python3
"""Build a Taipei EO/IR reference topic and an optional separate visual gallery."""

import argparse
import json
from pathlib import Path

from prepare_g63_motion import CELL, MAP, ROAD_Y, ROOT, SCALE, G63Source, write_json


def thermal(name, temperature, swir, mwir, lwir, **response):
    material = {
        "name": name, "temperature_k": temperature, "rho_tv": 1, "rho_swir": swir,
        "eps_mwir": mwir, "eps_lwir": lwir,
    }
    if response:
        material["thermal_response"] = response
    return material


PAINT = thermal("车身涂层（合成）", 293, .27, .82, .92, solar_gain_k=11, inertia_h=1.5)
GLASS = thermal("玻璃表面等效层（合成）", 292, .16, .65, .88, solar_gain_k=4, inertia_h=.9)
RUBBER = thermal("轮组胎面等效层（合成）", 294, .11, .93, .96, solar_gain_k=8, inertia_h=.7)
METAL = thermal("金属轮毂/卡钳等效层（合成）", 293, .5, .48, .62, solar_gain_k=6, inertia_h=.45)
HEATED = thermal("前盖上部加热区（合成）", 293, .27, .82, .92,
                 solar_gain_k=11, inertia_h=1.5, source_gain_k=28,
                 source_start_s=.10, source_run_s=2, source_tau_s=.35)


def region(low, high):
    return {"min_m": low, "max_m": high, "material": 1}


def spectral_chart(part):
    if part.startswith("wheel-"):
        return [RUBBER, METAL], [region([-.4, -.188, -.188], [.4, .188, .188])]
    if part.startswith("caliper-"):
        return [METAL], []
    if part.startswith("door-"):
        return [PAINT, GLASS], [region([-.36, .33, -1.15], [.36, .9, .05])]
    return [PAINT, HEATED], [region([-.81, 1.15, 1.08], [.81, 1.64, 2.05])]


def solid(id_, position, origin, dims, cell, material):
    return {
        "id": id_, "role": "structure", "position_m": position,
        "source": {"type": "box", "origin_m": origin, "dimensions": dims, "cell_size_m": cell},
        "physics": {"motion": "static"}, "material": material,
    }


def prepare_reference(directory, utc_hour):
    parts_dir = directory / "g63"
    parts_dir.mkdir(parents=True, exist_ok=True)
    parts = G63Source().prepare(parts_dir)
    context_map = directory / "taipei-eoir-context.map.json"
    context = json.loads(MAP.read_text())
    context["earth"].update(grid_size=257, imagery_size=1024,
                            coverage={"min_x": -8000, "max_x": 8000, "min_z": -8000, "max_z": 8000})
    write_json(context_map, context)
    terrain = {
        "id": "terrain", "role": "terrain",
        "source": {
            "type": "earth", "map": str(MAP),
            "earth": {"coverage": {"min_x": -128, "max_x": 128, "min_z": -128, "max_z": 128},
                      "grid_size": 129, "imagery_size": 256, "strict": True},
            "cell_size_m": 4, "bottom_m": -32, "mode": "hd", "thermal_landcover": "rgb-inferred-v1",
        },
    }
    road = solid("g63-road", [0, ROAD_Y, 4], [-7, -.5, -8], [28, 1, 40], .5, {
        "color_rgba": [.27, .29, .31, 1], "temperature_k": 295, "rho_tv": 1, "rho_swir": .18,
        "eps_mwir": .92, "eps_lwir": .96, "thermal_response": {"solar_gain_k": 15, "inertia_h": 3},
    })
    objects = [terrain, road]
    for part, data in parts.items():
        x, y, z = data.get("pivot_m", (0, 0, 0))
        palette, regions = spectral_chart(part)
        obj = {
            "id": part, "role": "target", "position_m": [x, ROAD_Y + y, z],
            "physics": {"motion": "static"},
            "source": {"type": "mesh", "path": f"g63/{part}.glb", "units_to_metres": SCALE,
                       "voxel_size_m": CELL, "up_axis": "y", "surface_detail": "source_clipped",
                       "fill_interior": False},
            "material": {k: v for k, v in palette[0].items() if k != "name"},
        }
        if regions:
            obj["sensor_materials"] = {"palette": palette, "regions": regions}
        objects.append(obj)

    # Identical visible appearance, independently fixed synthetic temperatures.
    plates = []
    for suffix, temperature, z in (("cool", 293, 1.57), ("warm", 323, .66)):
        position = [2.30, ROAD_Y + .50, z]
        plates.append({"object": f"reference-{suffix}", "front_centre_m": [2.36, position[1], z],
                       "temperature_k": temperature})
        objects.append(solid(f"reference-{suffix}", position, [-.06, -.30, -.35], [2, 10, 12], .06, {
            "color_rgba": [.33, .34, .35, 1], "temperature_k": temperature,
            "rho_tv": 1, "rho_swir": .1, "emissivity": 1, "eps_mwir": 1, "eps_lwir": 1,
        }))

    eye = [7.1, 12.5, 6.4]
    target = [.35, ROAD_Y + .95, .5]
    equipment_path = "taipei-g63-eoir.vequipment.json"
    scene_path = "taipei-g63-eoir.vscene.json"
    topic_path = "taipei-g63-eoir.vtopic.json"
    write_json(directory / scene_path, {
        "format": "voxel-scene-v1", "fixed_step_seconds": .02,
        "geo_anchor": {"lat": 25.0747, "lon": 121.5422, "alt": 20.0},
        "utc_origin": {"year": 2026, "month": 9, "day": 10, "hours_utc": utc_hour, "time_scale": 1},
        "objects": objects,
    })
    write_json(directory / topic_path, {
        "format": "earth-scene-topic-v1", "name": "台北 · G 63 多谱段与合成温标",
        "scene": scene_path, "earth_map": context_map.name, "paused": False,
        "sky": {"show_atmosphere": True, "time_scale": 1, "visibility": 30000},
        "clouds": {"cover": 0, "volume": True, "cumulus_count": 0},
        "camera": {"eye_m": eye, "target_m": target}, "equipment": equipment_path,
        "terrain_paging": "quad-v1",
    })
    profile = json.loads((ROOT / "config/equipment/taipei-eoir-profiles.json").read_text())
    devices = [{
        **item, "platform_id": 76, "platform_name": "台北光电参考观测站", "platform_kind": "sensor_site",
        "aperture": {"position_m": eye, "look_at_m": target, "up": [0, 1, 0]},
    } for item in profile["profiles"]]
    write_json(directory / equipment_path, {
        "format": "voxel-equipment-v1", "topic": topic_path, "visibility_m": 30000, "equipment": devices,
    })
    write_json(directory / "taipei-g63-eoir-reference.json", {
        "profile_provenance": profile["provenance"], "material_provenance": "synthetic engineering values",
        "g63_cell_size_m": CELL, "reference_plates": plates,
    })
    print(directory / topic_path)


def prepare_gallery(directory):
    earth = ROOT / "config/earth"
    coast = json.loads((earth / "taipei-integrated.vscene.json").read_text())
    ship, terrain = coast["objects"]
    ship["source"]["path"] = str((earth / ship["source"]["path"]).resolve())
    ship["physics"] = {"motion": "static"}
    ship.pop("material", None)
    ship.pop("velocity_mps", None)
    terrain["source"]["map"] = str(MAP)
    terrain["source"]["sea_surface_mask"]["map"] = str(earth / "taipei-sea-level.map.json")
    coast["ocean"]["reference_surface"]["map"] = str(earth / "taipei-sea-level.map.json")
    coast["ocean"]["provenance"] = {
        "sea_level": "Local reference sea level; no surveyed tide.",
        "vessel": "Static demonstration of existing model geometry at metre scale.",
    }
    aircraft = json.loads((earth / "taipei-equipment.vscene.json").read_text())["objects"][-1]["source"]
    aircraft["path"] = str((earth / aircraft["path"]).resolve())
    helicopter = {
        "type": "mesh", "path": str(ROOT / "models/AH-64/AH-64.vsgb"), "up_axis": "z",
        "units_to_metres": 1, "max_dimension": 48, "fill_interior": True,
    }
    coast["objects"] = [ship, terrain, {
        "id": "visual-ah64", "role": "target", "position_m": [51, 50, 23],
        "physics": {"motion": "static"}, "source": helicopter,
    }, {
        "id": "visual-f16", "role": "target", "position_m": [-31, 52, 65],
        "physics": {"motion": "static"}, "source": aircraft,
    }]
    gallery_scene = "taipei-eoir-gallery.vscene.json"
    gallery_topic = "taipei-eoir-gallery.vtopic.json"
    write_json(directory / gallery_scene, coast)
    write_json(directory / gallery_topic, {
        "format": "earth-scene-topic-v1", "name": "台北外海 · AH-64 / F-16 / CG-57 模型展示",
        "scene": gallery_scene, "earth_map": str(earth / "default.map.json"), "paused": True,
        "sky": {"show_atmosphere": True, "time_scale": 1, "visibility": 30000},
        "clouds": {"cover": .15, "volume": True, "cumulus_count": 18},
        "camera": {"eye_m": [96, 59, 145], "target_m": [0, 22, 28]},
        "equipment": {"format": "voxel-equipment-v1", "visual_only": True, "equipment": []},
    })
    print(directory / gallery_topic)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--utc-hour", type=float, default=4, help="Reference camera test UTC hour (0–24).")
    parser.add_argument("--gallery", action="store_true", help="Include static platform display on Taipei coast.")
    args = parser.parse_args()
    if not 0 <= args.utc_hour < 24:
        parser.error("--utc-hour must be in [0, 24)")
    directory = args.output.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    prepare_reference(directory, args.utc_hour)
    if args.gallery:
        prepare_gallery(directory)


if __name__ == "__main__":
    main()
