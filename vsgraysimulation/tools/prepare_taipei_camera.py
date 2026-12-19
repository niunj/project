#!/usr/bin/env python3
"""Prepare the Taipei civil camera-stage reference with exposure and optics probes."""

import argparse
from copy import deepcopy
import json
from pathlib import Path

from prepare_taipei_eoir import ROAD_Y, ROOT, prepare_reference, solid, write_json


def chart():
    # Adjacent materials share a plane. The slight yaw keeps the edge
    # oblique to the detector rows, including at the centre of each patch.
    samples = [
        ("low-gray", [.10, .10, .10, 1]),
        ("mid-gray", [.38, .38, .38, 1]),
        ("high-gray", [.82, .82, .82, 1]),
        ("red", [.68, .08, .08, 1]),
        ("green", [.10, .58, .10, 1]),
        ("blue", [.10, .14, .72, 1]),
    ]
    for i, (name, rgb) in enumerate(samples):
        row, col = divmod(i, 3)
        patch = solid(f"camera-chart-{name}", [1.35, ROAD_Y + .07, -2.8],
                      [(col-1.5)*.40, 0, (row-1)*.48], [10, 2, 12], .04,
                      {"color_rgba": rgb, "rho_tv": 1})
        patch["rotation_deg"] = [0, 12, 0]
        yield patch


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    directory = args.output.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    prepare_reference(directory, 4)
    topic_path = directory / "taipei-g63-eoir.vtopic.json"
    scene_path = directory / "taipei-g63-eoir.vscene.json"
    equipment_path = directory / "taipei-g63-eoir.vequipment.json"
    scene = json.loads(scene_path.read_text())
    scene["objects"].extend(chart())
    topic = json.loads(topic_path.read_text())
    topic["name"] = "台北 · G 63 固定曝光、RAW 与相机 ISP"
    equipment = json.loads(equipment_path.read_text())
    reference = equipment["equipment"][0]
    profiles = json.loads((ROOT / "config/equipment/taipei-visible-camera-profiles.json").read_text())
    devices = []
    for id_, name, stage, integration_ms in [
        (7611, "彩色相机 · 0.12 ms · P0/RAW/P4", "P4", .12),
        (7612, "彩色相机 · 0.24 ms · RAW/P4", "P4", .24),
        (7613, "单色相机 · 12 位 RAW", "P3", .065),
        (7614, "焦平面 · 四点曝光积分", "P2", .12),
        (7615, "焦平面 · 单点参考", "P2", .12),
    ]:
        spec = deepcopy(profiles["base"])
        spec.update(id=id_, name=name, output=stage)
        for key in ("platform_id", "platform_name", "platform_kind", "aperture"):
            spec[key] = reference[key]
        spec["detector"]["integration_ms"] = integration_ms
        camera = spec["camera_model"]
        camera["record_raw"] = stage == "P4"
        camera["record_aperture"] = id_ == 7611
        if id_ == 7613:
            camera.update(channels="mono", profile_id="reference-mono-320")
        if id_ == 7614:
            camera["exposure_samples"] = 4
        devices.append(spec)
    equipment["equipment"] = devices
    write_json(directory / "taipei-camera-source.json", {"profile_provenance": profiles["provenance"]})
    write_json(scene_path, scene)
    write_json(equipment_path, equipment)
    write_json(topic_path, topic)


if __name__ == "__main__":
    main()
