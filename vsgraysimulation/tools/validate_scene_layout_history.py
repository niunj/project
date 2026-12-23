#!/usr/bin/env python3
"""Exercise shared layout history and immutable publication in an isolated local service."""

import argparse
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
from urllib.error import HTTPError
from urllib.parse import quote
from urllib.request import ProxyHandler, Request, build_opener


LOCAL_HTTP = build_opener(ProxyHandler({}))


class Client:
    def __init__(self, address):
        self.origin = address + "/api/v1"
        self.id = ""
        self.id = self.request("/sessions", "POST", {"client_kind": "browser"}, 201)["client_id"]

    def request(self, path, method="GET", body=None, status=200):
        data = None if body is None else json.dumps(body).encode()
        request = Request(self.origin + path, data=data, method=method, headers={
            "X-Client-Id": self.id, "Content-Type": "application/json",
        })
        try:
            with LOCAL_HTTP.open(request, timeout=10) as response:
                actual, payload = response.status, response.read()
        except HTTPError as error:
            actual, payload = error.code, error.read()
        assert actual == status, (path, actual, payload[:500])
        return json.loads(payload) if payload else None


def listen(executable, root, data, log, catalog=None):
    environment = dict(os.environ, XDG_DATA_HOME=str(data))
    command = [str(executable), "--project-root", str(root), "--port", "0"]
    if catalog is not None:
        command.extend(("--catalog", str(catalog)))
    process = subprocess.Popen(
        command, cwd=root, env=environment, stdout=subprocess.PIPE, stderr=log, text=True,
    )
    ready, _, _ = select.select([process.stdout], [], [], 20)
    address = process.stdout.readline().strip() if ready else ""
    if not address.startswith("LISTENING http://127.0.0.1:"):
        stop(process)
        raise RuntimeError("The isolated scene service failed to start. See the service log.")
    return process, address.split(" ", 1)[1]


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
    process.stdout.close()


def workflow(address):
    first, second = Client(address), Client(address)
    projects = first.request("/projects")["projects"]
    project = next(item for item in projects if item["project_id"] == "taipei-coast")
    scope = f"/projects/{project['project_id']}"
    base = quote(project["published_revision_id"], safe="")

    def url(path):
        return f"{scope}/{path}?revision={base}"

    layout = first.request(url("layout"))
    assert layout["revision"] == 0 and not layout["positions"]
    published_base = first.request(url("layout-publications"), "POST", {"expected_revision": 0}, 201)
    zero_id = published_base["snapshot_id"]
    assert published_base["layout_revision"] == 0
    assert not first.request(url(f"layout-publications/{zero_id}"))["editable"]

    left, right = [item["id"] for item in layout["objects"] if item["editable"]][:2]
    expected = {left: [20.0, 200.0, 30.0], right: [110.0, 100.0, -40.0]}
    for client, object_id, revision in ((first, left, 1), (second, right, 2)):
        state = client.request(url("layout"), "PUT", {
            "expected_revision": 0, "position_updates": {object_id: expected[object_id]},
        })
        assert state["revision"] == revision
    assert state["positions"] == expected
    conflict = first.request(url("layout"), "PUT", {
        "expected_revision": 0, "position_updates": {left: [20, 200, 31]},
    }, 409)
    assert conflict["code"] == "field_conflict"

    head = first.request(url("layout-publications"), "POST", {"expected_revision": 2}, 201)
    snapshot = head["snapshot_id"]
    assert snapshot != zero_id and head == second.request(
        url("layout-publications"), "POST", {"expected_revision": 2}, 201
    )
    assert {item["snapshot_id"] for item in first.request(url("layout-publications"))["entries"]} == {
        snapshot, zero_id,
    }
    first.request(url("layout-restore"), "POST", {"expected_revision": 1, "target_revision": 0}, 409)
    restored = second.request(url("layout-restore"), "POST", {"expected_revision": 2, "target_revision": 0})
    assert restored["revision"] == 3 and not restored["positions"]
    assert restored["last_edit"]["restored_revision"] == 0
    history = first.request(url("layout-history"))
    assert [item["revision"] for item in history["entries"]] == [3, 2, 1, 0]
    assert [item["revision"] for item in first.request(url("layout-history") + "&before=2")["entries"]] == [1, 0]
    earlier = first.request(url("layout-history/2"))
    assert not earlier["editable"] and earlier["positions"] == expected
    pinned = second.request(url(f"layout-publications/{snapshot}"))
    assert not pinned["editable"] and pinned["positions"] == expected
    return url("layout"), url("layout-history"), url(f"layout-publications/{snapshot}"), snapshot, expected


def validate_package(address, project_id):
    client = Client(address)
    project = next(p for p in client.request("/projects")["projects"] if p["project_id"] == project_id)
    base = quote(project["published_revision_id"], safe="")
    paths = f"/projects/{project_id}"
    layout = client.request(f"{paths}/layout?revision={base}")
    assert layout["revision"] == 0 and layout["objects"]
    assert all(not item["editable"] for item in layout["objects"])
    publication = client.request(f"{paths}/layout-publications?revision={base}", "POST",
                                 {"expected_revision": 0}, 201)
    pinned = client.request(f"{paths}/layout-publications/{publication['snapshot_id']}?revision={base}")
    assert not pinned["editable"] and pinned["objects"] == layout["objects"]
    print(f"Packaged project {project_id} published its immutable base at draft revision zero.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--service", type=Path, default=Path("build/service/vsgraysim_sim_service"))
    parser.add_argument("--log", type=Path)
    parser.add_argument("--catalog", type=Path, default=Path("config/service/projects.json"), help="Catalog within the selected project root")
    parser.add_argument("--package-project", help="Also validate revision-zero publication of this packaged project")
    args = parser.parse_args()
    root = args.root.resolve()
    executable = (root / args.service).resolve()
    with tempfile.TemporaryDirectory(prefix="vsgraysim-layout-history-") as work:
        data = Path(work) / "data"
        log_path = args.log or Path(work) / "service.log"
        with log_path.open("w+") as log:
            process, address = listen(executable, root, data, log, args.catalog)
            try:
                layout, history, publication, snapshot, expected = workflow(address)
                if args.package_project:
                    validate_package(address,args.package_project)
            finally:
                stop(process)

            process, address = listen(executable, root, data, log, args.catalog)
            try:
                resumed = Client(address)
                assert resumed.request(layout)["revision"] == 3
                assert resumed.request(history)["earliest_revision"] == 0
                assert resumed.request(publication)["positions"] == expected
                artifact, = data.rglob(snapshot + ".json")
                broken = json.loads(artifact.read_text(encoding="utf-8"))
                broken["payload"]["layout"]["positions"] = {}
                artifact.write_text(json.dumps(broken), encoding="utf-8")
                assert resumed.request(publication, status=503)["code"] == "publication_integrity"
            finally:
                stop(process)
    print("Shared draft merge, restore, durable history, revision-zero publication and artifact integrity passed.")


if __name__ == "__main__":
    main()
