"""Exercise a real engine worker with a visual Earth topic and no display lease."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def run(worker, topic, capture, output):
    generation = "native-check"
    with tempfile.TemporaryDirectory(prefix="earth-worker-") as folder:
        root = Path(folder)
        proc = subprocess.Popen([worker, "--engine-worker", topic, root, generation],
                                 env=dict(os.environ, VSGRAYSIM_MANAGED_RUN="1",
                                          VSGRAYSIM_CLOUD_PUBLICATION_DIR=folder),
                                 stdin=subprocess.PIPE, text=True)
        def wait(predicate):
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                if (root / "status.json").exists():
                    state = json.loads((root / "status.json").read_text())
                    if state.get("error") or state.get("command_error"):
                        raise RuntimeError(state.get("error") or state["command_error"])
                    if predicate(state):
                        return state
                if proc.poll() is not None:
                    raise RuntimeError(f"worker exited with {proc.returncode}")
                time.sleep(.04)
            raise TimeoutError("waiting for engine worker")

        def send(command, seq, **payload):
            request = dict(generation=generation, seq=seq, command=command,
                           valid_until_ms=int(time.monotonic()*1000)+60000, **payload)
            print(json.dumps(request), file=proc.stdin, flush=True)

        try:
            initial = wait(lambda s: s.get("initialized") and "local_cloud" in s)
            send("subscriptions", 0, devices=[], world=True)
            target = initial["tick"] + 10
            send(f"play_to:{target}", 1)
            final = wait(lambda s: s["ack"] == 1 and s["tick"] == target and not s["running"])
            cloud = final["earth"]["voxel_scene"]["local_cloud"]
            data = Path(cloud["file"]).read_bytes()
            if (int(cloud["field_tick"]) != target or cloud["sha256"] != hashlib.sha256(data).hexdigest() or
                    int(cloud["revision"]) <= int(initial["local_cloud"]["revision"])):
                raise ValueError("cloud publication did not advance coherently")
            send("pause", 2)
            paused = wait(lambda s: s["ack"] == 2)
            if paused["tick"] != target or paused["local_cloud"] != final["local_cloud"]:
                raise ValueError("paused field changed")
            print(json.dumps(dict(tick=target, revision=cloud["revision"], sha256=cloud["sha256"],
                                  load_ms=initial["load_ms"], field_tick=cloud["field_tick"])), flush=True)
            if capture:
                folder = root / "capture"
                subprocess.run([capture, "--published-cloud-capture", topic, folder, root / "status.json"],
                               timeout=240, check=True)
                # The existing capture command uses historical file names for all regions.
                report = json.loads((folder / "qt-taipei.json").read_text())
                if (report["backend"] != "native_vulkan" or report["tick"] != target or
                        int(report["cloud_revision"]) != int(cloud["revision"]) or
                        int(report["cloud_field_tick"]) != target or
                        report["cloud_sha256"] != cloud["sha256"]):
                    raise ValueError("presented Qt frame differs from the paused worker publication")
                output.mkdir(parents=True, exist_ok=True)
                (output / "qt-published.png").write_bytes((folder / "qt-taipei.png").read_bytes())
                (output / "qt-published.json").write_text(json.dumps(report, indent=2) + "\n")
                print("PASS: Qt and worker agree on tick, cloud revision and field hash", flush=True)
            send("shutdown", 3)
            if proc.wait(timeout=15):
                raise RuntimeError("worker failed during shutdown")
        finally:
            proc.stdin.close()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    parser.add_argument("topic", type=Path)
    parser.add_argument("--capture", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.capture and not args.output:
        parser.error("--output is required with --capture")
    run(args.worker.resolve(), args.topic.resolve(), args.capture, args.output)
