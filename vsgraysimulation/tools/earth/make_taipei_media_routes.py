"""Reference routes for the Taipei coast earth-rendering regression."""

import argparse
import json
from pathlib import Path


def camera_at(time, keyframes):
    for first, second in zip(keyframes, keyframes[1:]):
        if time <= second[0]:
            blend = (time - first[0]) / (second[0] - first[0])
            return tuple(a + (b - a) * blend for a, b in zip(first[1:], second[1:]))
    return keyframes[-1][1:]


def write_route(path, times, keyframes):
    with path.open("w", encoding="ascii") as output:
        output.write("# seconds eye_e eye_up eye_s target_e target_up target_s\n")
        for time in times:
            pose = camera_at(time, keyframes)
            output.write(f"{time:.6f} " + " ".join(f"{value:.6f}" for value in pose) + "\n")


def write_forward_scene(directory):
    source = Path(__file__).resolve().parents[2] / "config/earth/taipei-coast-ocean.vscene.json"

    def resolve_paths(value):
        if isinstance(value, dict):
            return {
                k: str((source.parent / v).resolve())
                if k in ("map", "path") and isinstance(v, str) else resolve_paths(v)
                for k, v in value.items()
            }
        if isinstance(value, list):
            return [resolve_paths(v) for v in value]
        return value

    scene = resolve_paths(json.loads(source.read_text(encoding="utf-8")))
    vessel = next(item for item in scene["objects"] if item["id"] == "vessel")
    # This model has a local +Z bow. The stock scene is a reverse-load test.
    vessel["rotation_deg"] = [0, 180, 0]
    vessel["velocity_mps"] = [0, 0, -3.4]
    (directory / "taipei-forward.vscene.json").write_text(
        json.dumps(scene, ensure_ascii=False, indent=2) + "\n", encoding="utf-8",
    )


def main():
    command = argparse.ArgumentParser(description=__doc__)
    command.add_argument("directory", type=Path)
    directory = command.parse_args().directory
    directory.mkdir(parents=True, exist_ok=True)
    write_forward_scene(directory)

    # Cloud #23 in the September 10 Taipei coastal scene. The flight moves
    # from its southern shoulder through the edge, at about 95 m/s.
    write_route(directory / "single-cloud.route", [3.0 + i * .04 for i in range(241)], [
        (3.0, 3540, 1850, 3610, 3383, 1869, 2032),
        (12.6, 3490, 1880, 2670, 3383, 1869, 2032),
    ])
    write_route(directory / "wind-hold.route", [8.0 + i * .04 for i in range(51)], [
        (8.0, 3500, 1860, 3150, 3383, 1869, 2032),
        (10.0, 3500, 1860, 3150, 3383, 1869, 2032),
    ])

    # Corresponds to a 0.02 s scene with series FIRST_STEP=125 STRIDE=25 COUNT=31.
    times = [2.5 + i * .5 for i in range(31)]
    write_route(directory / "coastal-descent.route", times, [
        (2.5, 3890, 2200, 3970, 3383, 1660, 2032),
        (5.5, 3300, 1870, 3830, 2750, 1390, 2980),
        (9.5, 2690, 1520, 5100, -1520, 300, 8300),
        (12.5, 1700, 1040, 3730, -4200, 180, 7300),
        (15.5, 750, 530, 1890, -2200, 40, 2800),
        (17.5, 165, 63, 224, -10, 4, 6),
    ])
    write_route(directory / "vessel-water.route", times, [
        (2.5, 88, 26, 141, 0, 4, 60),
        (17.5, 54, 17, 109, -5, 3, 45),
    ])


if __name__ == "__main__":
    main()
