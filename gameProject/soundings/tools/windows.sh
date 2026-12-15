#!/usr/bin/env bash
# Cross-compile on Linux with MinGW-w64 and the desktop build's generated headers.
set -euo pipefail
cd "$(dirname "$0")/.."
cpp="${GODOT_CPP:-build/_deps/godot_cpp-src}"
gen=build/_deps/godot_cpp-build/gen
cxx="${MINGW_CXX:-x86_64-w64-mingw32-g++}"
test -f "$gen/include/godot_cpp/classes/ref_counted.hpp" || { echo "Build the desktop extension first"; exit 1; }
cargo rustc --locked --release --target x86_64-pc-windows-gnu --crate-type staticlib
mkdir -p build/windows godot/bin/Windows/AMD64
export cpp gen cxx
compile_windows() {
  local src="$1" out="build/windows/$(echo "$1" | tr / _).o"
  "$cxx" -std=c++17 -O2 -fno-exceptions -DWINDOWS_ENABLED -DNOMINMAX \
    -DGDEXTENSION -DTHREADS_ENABLED -I"$cpp/include" -I"$cpp/gdextension" -I"$gen/include" -Isdk/include -c "$src" -o "$out"
}
export -f compile_windows
find "$cpp/src" "$gen/src" bindings/godot -name '*.cpp' -print0 | xargs -0 -n1 -P4 bash -c 'compile_windows "$1"' _
"$cxx" -shared -static -s build/windows/*.o target/x86_64-pc-windows-gnu/release/libsoundings.a \
    -lws2_32 -luserenv -lbcrypt -lntdll -ladvapi32 -lole32 -lshell32 -o godot/bin/Windows/AMD64/snd_godot.dll
