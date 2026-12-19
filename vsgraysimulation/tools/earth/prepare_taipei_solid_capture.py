#!/usr/bin/env python3
"""Prepare formal Taipei ray-render acceptance scenes and fixed cameras."""

import argparse
from copy import deepcopy
import json
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
EARTH = ROOT / "config" / "earth"
MAP = EARTH / "taipei-region.map.json"
CAR = ROOT / "models" / "Mercedes-AMG-G63" / "mercedes-amg-g63.glb"
G63_CELL_M = 0.024559380595649348
G63_SCALE = 99.6212198196
CAR_GROUND_M = 6.344446028466882
VIEW = {"eye_m": [4.1, 9.1, 5.2], "target_m": [0.0, 7.45, 0.0]}
EDIT_VIEW = {"eye_m": [-12.0, 17.0, 14.0], "target_m": [-1.0, 5.8, 2.0]}


def write_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def local_scene():
    return {
        "format": "voxel-scene-v1",
        "geo_anchor": {"lat": 25.0747, "lon": 121.5422, "alt": 20.0},
        "utc_origin": {"year": 2026, "month": 9, "day": 10, "hours_utc": 4, "time_scale": 0},
        "fixed_step_seconds": 0.02,
        "weather": {"initial": {"preset": "clear", "cloud_cover": 0}},
        "objects": [
            {
                "id": "taipei-terrain",
                "role": "terrain",
                "source": {
                    "type": "earth",
                    "map": str(MAP),
                    "earth": {
                        "coverage": {"min_x": -80, "max_x": 80, "min_z": -80, "max_z": 80},
                        "grid_size": 81,
                        "imagery_size": 256,
                        "strict": True,
                    },
                    "cell_size_m": 2.0,
                    "bottom_m": -24.0,
                    "voxel_surface": "smooth",
                    "mode": "voxel",
                },
            },
            {
                "id": "g63-body",
                "role": "target",
                "position_m": [0.0, CAR_GROUND_M, 0.0],
                "physics": {"motion": "prescribed"},
                "source": {
                    "type": "mesh",
                    "path": str(CAR),
                    "units_to_metres": G63_SCALE,
                    "voxel_size_m": G63_CELL_M,
                    "up_axis": "y",
                    "surface_detail": "source_clipped",
                    "fill_interior": False,
                },
                "pose_track": [
                    {"seconds": time, "position_m": [x, CAR_GROUND_M, 0.0], "rotation_xyzw": [0, 0, 0, 1]}
                    for time, x in [(0.0, 0.0), (0.1, 0.0), (0.3, 0.3), (0.5, 0.3)]
                ],
            },
        ],
        "events": [
            {
                "tick": 20,
                "kind": "damage",
                "object": "taipei-terrain",
                "space": "object",
                "point_m": [-4.0, 5.5, 3.0],
                "radius_m": 3.25,
            }
        ],
    }


def coast_scene():
    reference = json.loads((EARTH / "taipei-coast-ocean.vscene.json").read_text(encoding="utf-8"))
    terrain = deepcopy(next(obj for obj in reference["objects"] if obj["id"] == "taipei-coast"))
    source = terrain["source"]
    # Use the same public shoreline source and reference-water mask. A local
    # rectangle keeps the first GPU test independent of globe streaming.
    source["earth"].update(
        grid_size=241, imagery_size=1024,
        coverage={"min_x": -6800, "max_x": -3800, "min_z": 6200, "max_z": 9200},
    )
    source.update(map=str(MAP), cell_size_m=20, mode="voxel", hd_subdivisions=1)
    source["sea_surface_mask"]["map"] = str(EARTH / "taipei-sea-level.map.json")
    reference["ocean"]["reference_surface"]["map"] = str(EARTH / "taipei-sea-level.map.json")
    reference["objects"] = [terrain]
    return reference


def write_topic(directory, name, scene_name, camera, platforms=()):
    write_json(directory / f"{scene_name}.vtopic.json", {
        "format": "earth-scene-topic-v1", "name": name,
        "scene": f"{scene_name}.vscene.json", "earth_map": str(MAP),
        "paused": True, "camera": camera,
        "equipment": {
            "format": "voxel-equipment-v1", "visual_only": True,
            "equipment": [], "platforms": list(platforms),
        },
    })


def write_route(path, camera, times):
    coordinates = " ".join(str(value) for value in camera["eye_m"] + camera["target_m"])
    path.write_text("".join(f"{time:.6f} {coordinates}\n" for time in times), encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    directory = parser.parse_args().output.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    write_json(directory / "taipei-solids.vscene.json", local_scene())
    write_topic(directory, "台北 · 固体体素与 G 63 验收", "taipei-solids", VIEW, (
        {"id": 963, "name": "Mercedes-AMG G 63", "kind": "ground-vehicle",
         "model_id": "mercedes-amg-g63", "object": "g63-body"},
    ))
    # Export with `series ... 0 5 6` to sample the hold, rigid move, and dirty
    # terrain along the exact same fixed camera path in both render variants.
    write_route(directory / "solid-motion-edit.route", EDIT_VIEW, [tick * 0.02 for tick in range(0, 26, 5)])
    write_json(directory / "taipei-solids-coast.vscene.json", coast_scene())
    coast_view = {"eye_m": [-3400, 850, 5100], "target_m": [-5500, 50, 7800]}
    write_topic(directory, "台北海岸 · 固体体素与海洋合成", "taipei-solids-coast", coast_view)


if __name__ == "__main__":
    main()
