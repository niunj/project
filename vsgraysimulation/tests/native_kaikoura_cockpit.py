"""Run the native Qt cockpit acceptance at a local pose over the Kaikoura survey.

The temporary topic references the original terrain, sea and buildings. It does
not republish a region or change its geodetic anchor, UTC or occupancy settings.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def absolute_sources(value, base):
    if isinstance(value, list):
        for item in value:
            absolute_sources(item, base)
    elif isinstance(value, dict):
        for key, item in value.items():
            if key in ("path", "map") and isinstance(item, str):
                value[key] = str((base / item).resolve(strict=True))
            else:
                absolute_sources(item, base)


def run(binary, output):
    root = Path(__file__).resolve().parents[1]
    topic_path = root / "config/earth/kaikoura-detail.topic.json"
    topic = json.loads(topic_path.read_text())
    source = (topic_path.parent / topic["scene"]).resolve(strict=True)
    scene = json.loads(source.read_text())
    absolute_sources(scene, source.parent)
    # The runtime has 256 slots. In this temporary copy replace the farthest
    # building behind the camera, keeping every terrain and water source.
    if len(scene["objects"]) == 256:
        behind = max((obj for obj in scene["objects"] if obj["role"] == "structure"),
                     key=lambda obj: obj["position_m"][2])
        scene["objects"].remove(behind)
        print("Temporary cockpit slot replaces", behind["id"], flush=True)
    scene["objects"].append({
        "id": "aircraft", "role": "target", "position_m": [0, 280, 230],
        "source": {"type": "mesh", "path": str(root / "models/F-16/F-16.obj"),
                   "max_dimension": 128, "fill_interior": True, "surface_detail": "source_clipped"},
        "physics": {"motion": "prescribed", "fracture": False, "support": "none"},
    })
    with tempfile.TemporaryDirectory(prefix="kaikoura-hud-") as folder:
        fixture = Path(folder) / "cockpit.vscene.json"
        fixture.write_text(json.dumps(scene))
        topic["scene"] = str(fixture)
        topic["earth_map"] = str((topic_path.parent / topic["earth_map"]).resolve(strict=True))
        test_topic = Path(folder) / "cockpit.topic.json"
        test_topic.write_text(json.dumps(topic))
        subprocess.run([binary, "--native-hud-capture", test_topic, output], check=True, timeout=240)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    run(args.binary.resolve(), args.output.resolve())
