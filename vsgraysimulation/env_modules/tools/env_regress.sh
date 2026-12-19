#!/usr/bin/env bash
# Capture a fresh frame from the native Earth test program.
set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${BUILD_DIR:-$SCRIPT_DIR/../../build/source-release}"
VIEWER="${EARTH_CAPTURE_TEST:-$BUILD_DIR/gui/sim_earth_gui_tests}"
OUTPUT="${1:-/tmp/env_regress}"
if [ ! -x "$VIEWER" ]; then
    echo "[FAIL] 缺少地球测试程序: $VIEWER" >&2
    exit 1
fi

mkdir -p "$OUTPUT"
# Only publish a fresh capture from the current process.
PARTIAL="$(mktemp -d "$OUTPUT/.earth-capture.XXXXXX")"
trap 'rm -rf -- "$PARTIAL"' EXIT
if ! env -u LD_LIBRARY_PATH QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb}" \
    VSGRAYSIM_BENCH_EARTH_SCENE="${VSGRAYSIM_BENCH_EARTH_SCENE:-$SCRIPT_DIR/../../config/earth/global-voxel.scene.json}" \
    timeout "${EARTH_CAPTURE_TIMEOUT:-300}" "$VIEWER" --native-volume-capture "$PARTIAL/voxel-earth.png" \
    >"$OUTPUT/voxel-earth.log" 2>&1; then
    echo "[FAIL] 地球测试程序失败，见 $OUTPUT/voxel-earth.log" >&2
    exit 1
fi
if ! signature=$(od -An -tx1 -N 8 "$PARTIAL/voxel-earth.png" 2>/dev/null) ||
   [ "$signature" != " 89 50 4e 47 0d 0a 1a 0a" ]; then
    echo "[FAIL] 地球测试程序未生成 PNG 截图" >&2
    exit 1
fi
mv -f -- "$PARTIAL/voxel-earth.png" "$OUTPUT/voxel-earth.png"
echo "[PASS] $OUTPUT/voxel-earth.png"
