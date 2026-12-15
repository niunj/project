#!/usr/bin/env bash
# Build the ARM64 GDExtension using the generated headers from the desktop build.
set -euo pipefail
cd "$(dirname "$0")/.."
toolchain="${TOOLCHAIN:-${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT}/toolchains/llvm/prebuilt/linux-x86_64}"
cpp="${GODOT_CPP:-build/_deps/godot_cpp-src}"
gen=build/_deps/godot_cpp-build/gen
test -f "$gen/include/godot_cpp/classes/ref_counted.hpp" || { echo "Build the desktop extension first"; exit 1; }
cargo rustc --locked --release --target aarch64-linux-android --crate-type staticlib
mkdir -p build/android godot/bin/Android/aarch64
export cpp gen toolchain
compile_source() {
  local src="$1" out="build/android/$(echo "$1" | tr / _).o"
  "$toolchain/bin/clang++" --target=aarch64-linux-android24 --sysroot="$toolchain/sysroot" \
    -std=c++17 -O2 -fPIC -fvisibility=hidden -fno-exceptions -DANDROID_ENABLED -DUNIX_ENABLED \
    -DGDEXTENSION -DTHREADS_ENABLED -I"$cpp/include" -I"$cpp/gdextension" -I"$gen/include" -Isdk/include -c "$src" -o "$out"
}
export -f compile_source
find "$cpp/src" "$gen/src" bindings/godot -name '*.cpp' -print0 | xargs -0 -n1 -P4 bash -c 'compile_source "$1"' _
"$toolchain/bin/clang++" --target=aarch64-linux-android24 --sysroot="$toolchain/sysroot" -fuse-ld=lld \
  -shared -static-libstdc++ -Wl,--no-undefined,-z,max-page-size=16384,--exclude-libs,ALL -s \
  build/android/*.o target/aarch64-linux-android/release/libsoundings.a -ldl -llog -lm \
  -o godot/bin/Android/aarch64/libsnd_godot.so
