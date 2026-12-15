"""Collect already-built, local artifacts. Run after the release builds."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from hashlib import sha256
import os
os.chdir(Path(__file__).resolve().parents[1])
dist = Path("dist")
dist.mkdir(exist_ok=True)
notices = [Path("sdk/assets/FONT-LICENSE.txt"), *Path("docs/licenses").glob("*.txt")]
def sources():
    for directory in ("crates","sdk","bindings","tools","tests","examples","docs","godot"):
        for p in Path(directory).rglob("*"):
            if p.is_file() and not any(part in (".godot","bin","__pycache__") for part in p.parts) and p.suffix!=".uid":
                yield p
    for name in ("CMakeLists.txt","Cargo.toml","Cargo.lock","README.md",".gitignore"):
        yield Path(name)
def pack(name,files):
    with ZipFile(dist/name,"w",compression=ZIP_DEFLATED,compresslevel=5) as out:
        for p,dest in files:
            if dest=="docs/architecture.md" and name=="Soundings-SDK.zip":
                doc=Path(p).read_text()
                for ref in ("crates/","sdk/src/","examples/","tests/engine.rs","README.md"):
                    doc=doc.replace("](../"+ref,"](../source/"+ref)
                out.writestr(dest,doc)
            else:
                out.write(p,dest)
    with ZipFile(dist/name) as archive:
        assert archive.testzip() is None
    print(name,(dist/name).stat().st_size)
for platform,binaries in [("Linux-x64",["Soundings.x86_64","libsnd_godot.so"]),("Windows-x64",["Soundings.exe","snd_godot.dll"])]:
    pack("Soundings-"+platform+".zip",[(dist/name,name) for name in binaries]+[(p,"licenses/"+p.name) for p in notices])
src=[(p,str(p)) for p in sources()]
pack("Soundings-source.zip",src)
sdk=[
 ("target/release/libsoundings.so","linux-x64/libsoundings.so"),
 ("target/x86_64-pc-windows-gnu/release/soundings.dll","windows-x64/soundings.dll"),
 ("target/x86_64-pc-windows-gnu/release/libsoundings.dll.a","windows-x64/libsoundings.dll.a"),
 ("target/aarch64-linux-android/release/libsoundings.so","android-arm64/libsoundings.so"),
 ("target/aarch64-apple-ios/release/libsoundings.a","ios-arm64/libsoundings.a"),
 ("target/wasm32-unknown-unknown/release/soundings.wasm","web/soundings.wasm"),
 ("bindings/web/sdk.js","web/sdk.js"),("bindings/web/sdk.d.ts","web/sdk.d.ts"),
 ("sdk/include/soundings.h","include/soundings.h"),
 ("docs/abi.md","docs/abi.md"),("docs/products.md","docs/products.md"),
 ("docs/architecture.md","docs/architecture.md"),("tests/runtime.c","tests/runtime.c"),
 ("tests/test.c","tests/test.c"),("tests/grid.c","tests/grid.c"),
 ("tools/sources.json","tools/sources.json"),("tools/catalog.py","tools/catalog.py"),
 ("sdk/include/soundings.h","sdk/include/soundings.h"),
 *[(str(p),str(p)) for p in Path("docs/screenshots").glob("*.png")]]
pack("Soundings-SDK.zip",sdk+[(p,"source/"+dest) for p,dest in src])
with (dist/"SHA256SUMS").open("w") as out:
    for f in sorted([*dist.glob("*.zip"),dist/"Soundings.html",dist/"Soundings-arm64-test.apk"]):
        print(sha256(f.read_bytes()).hexdigest(),f.name,sep="  ",file=out)
