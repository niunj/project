"""Regenerate the third-party Rust notices from locally fetched locked packages."""
import json
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[1]
metadata = json.loads(subprocess.check_output(
    ["cargo", "metadata", "--locked", "--offline", "--all-features", "--format-version", "1"], cwd=root))
entries = []
seen = {}
for package in metadata["packages"]:
    if not package["source"]:
        continue
    key = package["name"] + " " + package["version"]
    directory = Path(package["manifest_path"]).parent
    entries.append(f'{key} {package["license"]} {package["repository"] or ""}'.strip())
    for path in sorted(directory.iterdir()):
        if not path.is_file() or not path.name.lower().startswith(("license", "licence", "notice", "copying")):
            continue
        text = "\n".join(s.rstrip() for s in path.read_text(encoding="utf8").strip().splitlines())
        if not text:
            continue
        if text in seen:
            entries.append(f"{path.name} — see {seen[text]}")
        else:
            seen[text] = f"{key} {path.name}"
            entries.extend([path.name, text])
    entries.append("")
(root / "docs/licenses/RUST-DEPENDENCIES.txt").write_text("\n".join(entries), encoding="utf8")
