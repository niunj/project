import base64
import os
import pathlib
import subprocess
import sys
import tempfile

script = pathlib.Path(sys.argv[1]).resolve()
png = base64.b64decode(
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMB/6XWwYQAAAAASUVORK5CYII="
)

with tempfile.TemporaryDirectory(prefix="earth_visual_contract_") as directory:
    root = pathlib.Path(directory)
    viewer = root / "viewer"
    viewer.write_text("#!/bin/sh\nexit 0\n")
    viewer.chmod(0o700)
    environment = dict(os.environ, EARTH_CAPTURE_TEST=str(viewer))
    output = root / "shots"
    output.mkdir()
    # A previously published image must neither hide failures nor be deleted.
    screenshot = output / "voxel-earth.png"
    screenshot.write_bytes(b"previous capture")

    def capture():
        return subprocess.run(
            ["bash", str(script), str(output)], env=environment, capture_output=True, text=True, timeout=20
        )

    result = capture()
    assert result.returncode != 0 and "[PASS]" not in result.stdout, "missing capture falsely passed"
    assert screenshot.read_bytes() == b"previous capture"

    viewer.write_text("#!/bin/sh\nexit 17\n")
    result = capture()
    assert result.returncode != 0, "failed render process falsely passed"
    assert screenshot.read_bytes() == b"previous capture"

    (root / "fixture.png").write_bytes(png)
    viewer.write_text('#!/bin/sh\n[ "$1" = --native-volume-capture ] && cp "$(dirname "$0")/fixture.png" "$2"\n')
    result = capture()
    assert result.returncode == 0 and "[PASS]" in result.stdout, result.stderr
    assert screenshot.read_bytes() == png
    assert not list(output.glob(".earth-capture.*")), "temporary output leaked"

print("PASS: native visual capture handles missing, stale, failed and fresh frames")
