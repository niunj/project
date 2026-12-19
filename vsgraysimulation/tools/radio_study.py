#!/usr/bin/env python3
"""Export a self-contained viewer from the engine's radio-study CLI."""
import argparse
import json
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parents[1]
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--engine", type=Path, default=root / "build" / "voxel_scene")
    args.add_argument("--scene", type=Path, default=root / "config/earth/taipei-80km.vscene.json")
    args.add_argument("--request", type=Path, default=root / "config/earth/taipei-radio-study.json")
    args.add_argument("--output", type=Path, required=True)
    options = args.parse_args()
    if options.output.suffix.lower() != ".html":
        args.error("--output must name an .html file")

    completed = subprocess.run([options.engine.resolve(), "radio-study", options.scene, options.request],
                               check=True, stdout=subprocess.PIPE, text=True)
    report = json.loads(completed.stdout)
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    report_json = json.dumps(report, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c")
    options.output.parent.mkdir(parents=True, exist_ok=True)
    options.output.write_text(template.replace("<!--REPORT-->", report_json, 1), encoding="utf-8")
    options.output.with_suffix(".json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n",
                                                  encoding="utf-8")


if __name__ == "__main__":
    main()
