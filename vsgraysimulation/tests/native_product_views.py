"""Check native presentation in the three Qt products on a paused project."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def verify(apps, topic, output):
    output.mkdir(parents=True, exist_ok=True)
    # Socket names must fit sockaddr_un even in a deeply nested build tree.
    with tempfile.TemporaryDirectory(prefix="vx-") as tmp:
        root = Path(tmp)
        env = dict(os.environ, VSGRAYSIM_FORMAL_CHAIN_DIR=tmp, VSGRAYSIM_NATIVE_PRODUCT_PROBE="1",
                   XDG_CONFIG_HOME=str(root / "settings"), VSGRAYSIM_IPC_DIRECTORY=str(root / "ipc"))
        (root / "ipc").mkdir()
        def check(role, process):
            until = time.monotonic() + 190
            while not (root / (role + ".json")).exists():
                if process.poll() is not None or time.monotonic() > until:
                    hint = [f.read_text() for f in root.glob(role + "-*.json")]
                    raise RuntimeError(f"{role} did not present a native frame: {hint}")
                time.sleep(.2)
            report = json.loads((root / (role + ".json")).read_text())
            if report["backend"] != "native_vulkan" or not report["objects"] or report["solid_fallbacks"]:
                raise ValueError(report)
            if report.get("compatibility_viewer") is not False:
                raise ValueError(f"{role} created a redundant graphics viewer")
            if role == "designer" and not report.get("grid_click_roundtrip"):
                raise ValueError("native toolbar did not switch and restore the grid")
            for suffix in (".json", "-earth.png"):
                (output / (role + suffix)).write_bytes((root / (role + suffix)).read_bytes())
            print(role, report, flush=True)
            return report

        def launch(binary, *args, hold=False):
            options = env.copy()
            if hold:
                options["VSGRAYSIM_HOLD_PRODUCT_PROBE"] = "1"
            return subprocess.Popen([apps / ("vsgraysim_" + binary), *args], env=options)

        def finish(proc):
            try:
                if proc.wait(timeout=25):
                    raise RuntimeError(f"{proc.args[0]} exited with {proc.returncode}")
            except subprocess.TimeoutExpired:
                proc.terminate()
                proc.wait(timeout=15)
                raise

        designer = launch("scene_designer", "--scene-topic", topic)
        try:
            design = check("designer", designer)
        finally:
            finish(designer)
        sim = launch("sim_control", topic, hold=True)
        try:
            main = check("simulation", sim)
            display = launch("control", "--workmode=mission")
            try:
                received = check("display", display)
            finally:
                finish(display)
            for key in ("objects", "tick", "content_revision", "scene_seconds"):
                if main[key] != received[key] or main[key] != design[key]:
                    raise ValueError(f"scene mismatch: {key}")
            if not main["cloud_sha256"] or main["cloud_sha256"] != received["cloud_sha256"]:
                raise ValueError("cloud publication mismatch")
        finally:
            (root / "release").touch()
            finish(sim)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apps", type=Path)
    parser.add_argument("topic", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    verify(args.apps.resolve(), args.topic.resolve(), args.output.resolve())
