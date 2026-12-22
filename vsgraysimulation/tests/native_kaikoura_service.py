"""Exercise both authored and stepped native frames on the Kaikoura project."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from validate_simulation_service import Client, wait


def verify(url, output):
    client = Client(url)

    def complete(job):
        def check():
            row = client.request("/jobs/" + job["job_id"])
            if row["state"] == "failed":
                raise RuntimeError(row)
            return row if row["state"] == "succeeded" else None
        return wait(check, tick=client.renew)

    def view(name, source, tick):
        start = time.monotonic()
        info = client.request("/views", dict(**source, camera={"preset": "scene", "input_revision": 1}), expected=201)
        path = "/views/" + info["view_id"]

        def capture(revision, after=""):
            headers = {"X-Client-Id": client.id, "X-Wait-For-Frame": "1"}
            if after:
                headers["X-After-Frame"] = after
            request = Request(client.origin + path + "/frame", headers=headers)
            with urlopen(request, timeout=10) as response:
                if response.status != 200:
                    return None
                backend = response.headers.get("X-Render-Backend")
                received = response.headers.get("X-Sim-Tick")
                if received != str(tick) or backend != "native_voxel":
                    raise ValueError((name, backend, received, tick))
                data = response.read()
                if not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9"):
                    raise ValueError("incomplete JPEG")
                token = response.headers.get("X-Frame-Token")
                camera = int(response.headers["X-Camera-Revision"])
                if not token or token == after or camera not in (1, revision):
                    raise ValueError((name, token, camera, revision))
                if camera != revision:
                    return None
                if not after:
                    (output / (name + ".jpg")).write_bytes(data)
                print(name, backend, received, response.headers.get("X-Gpu-Ms"),
                      response.headers.get("X-Render-Readback-Ms"), "camera", camera,
                      "elapsed_s", round(time.monotonic() - start, 3), flush=True)
                return token, data

        try:
            first, original = wait(lambda: capture(1), tick=client.renew)
            # The older request must not move a paused scene back to the original pose.
            start = time.monotonic()
            for revision, yaw in ((3, 7.), (2, 0.)):
                client.request(path + "/camera", dict(preset="scene", yaw_deg=yaw, input_revision=revision),
                               method="PUT", expected=204)
            _, moved = wait(lambda: capture(3, first), tick=client.renew)
            if moved == original:
                raise ValueError("camera revision advanced without changing the image")
        finally:
            client.request(path, method="DELETE", expected=204)

    try:
        project = dict(project_id="kaikoura", published_revision_id="initial")
        run = client.request("/runs", project, expected=202)
        complete(run)
        path = "/runs/" + run["run_id"]
        before = client.request(path)
        if before["state"] != "paused" or int(before["tick"]) != 0:
            raise ValueError(before)
        lease = client.lease(run, "run_control")
        client.lease(run, "world")
        time.sleep(.6)
        generation = run["generation_id"]
        complete(client.request(path + "/commands", dict(expected_generation_id=generation,
            control_lease_id=lease, command="step", expected_tick=str(before["tick"])), expected=202))
        after = client.request(path)
        if after["state"] != "paused" or int(after["tick"]) != 1:
            raise ValueError(after)
        view("authored", project, before["tick"])
        view("runtime", dict(run_id=run["run_id"], expected_generation_id=generation), after["tick"])
    finally:
        client.close()


def main(probe=verify, *, coastal_preview=False, configure_topic=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("service", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    topic = ROOT / "config/earth/kaikoura-detail.topic.json"
    entry = json.loads(topic.read_text())
    with tempfile.TemporaryDirectory(dir=ROOT, prefix=".kaikoura-test-") as tmp:
        # The service resolves a project inside the workspace. Keep its
        # editable revision files separate from the checked-in survey.
        test_topic = Path(tmp) / "kaikoura.vtopic.json"
        for key in ("scene", "earth_map"):
            entry[key] = str((topic.parent / entry[key]).resolve())
        if configure_topic:
            configure_topic(entry, Path(tmp))
        test_topic.write_text(json.dumps(entry))
        catalog = Path(tmp) / "catalog.json"
        catalog.write_text(json.dumps(dict(format="vsgraysim-service-projects-v1", projects=[
            dict(project_id="kaikoura", coastal_radar_preview=coastal_preview, name="Kaikoura", area="Kaikoura", description="Native terrain",
                 published_revision_id="initial", topic=str(test_topic.relative_to(ROOT)))])))
        with (args.output / "service.log").open("w") as log:
            process = subprocess.Popen([str(args.service.resolve()), "--port", "0", "--catalog",
                str(catalog.relative_to(ROOT))], cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
            try:
                start = process.stdout.readline()
                if not start:
                    raise RuntimeError("service failed to start, see service.log")
                def drain():
                    for line in process.stdout:
                        log.write(line)
                reader = threading.Thread(target=drain, daemon=True)
                reader.start()
                try:
                    probe(start.strip().split()[-1], args.output)
                finally:
                    process.terminate()
                    reader.join(timeout=5)
            finally:
                if process.poll() is None:
                    process.terminate()
                try:
                    process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main()
