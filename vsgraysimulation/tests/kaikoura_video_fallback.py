"""Keep Vulkan visible, hide CUDA and check a rejected NVENC handoff recovers."""
import os
import time
from urllib.request import Request, urlopen

from native_kaikoura_service import Client, main


def probe(url, output):
    client = Client(url)
    try:
        info = client.request("/views", dict(project_id="kaikoura", published_revision_id="initial",
                              video="h264", camera=dict(preset="scene", input_revision=1)), expected=201)
        path = "/views/" + info["view_id"]
        headers = {"X-Client-Id": client.id, "X-Wait-For-Frame": "1"}
        for rev in (1, 2):
            if rev > 1:
                client.request(path + "/camera", dict(preset="scene", input_revision=rev, yaw_deg=8),
                               method="PUT", expected=204)
            start = time.monotonic()
            while time.monotonic() - start < 90:
                with urlopen(Request(client.origin + path + "/frame", headers=headers), timeout=10) as r:
                    if r.status == 204:
                        continue
                    data, h = r.read(), r.headers
                headers["X-After-Frame"] = h["X-Frame-Token"]
                if int(h["X-Camera-Revision"]) != rev:
                    continue
                assert h["X-Video-Path"] == "host" and int(h["X-Host-Readback-Bytes"]) == 1440*900*4
                assert data.startswith(b"\xff\xd8") and h.get_content_type() == "image/jpeg"
                print("host fallback delivered revision", rev, flush=True)
                break
            else:
                raise TimeoutError(path)
        client.request(path, method="DELETE", expected=204)
    finally:
        client.close()


if __name__ == "__main__":
    os.environ["CUDA_VISIBLE_DEVICES"] = "-1"
    os.environ.pop("VSGRAYSIM_HOST_VIDEO", None)
    os.environ.pop("VSGRAYSIM_ISOLATED_VIEW_GPU", None)
    main(probe)
