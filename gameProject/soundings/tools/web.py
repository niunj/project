"""Package an offline browser viewer. No server or npm runtime required."""
from pathlib import Path
import base64, subprocess
base = Path(__file__).resolve().parents[1]
subprocess.run(["cargo","build","--locked","--release","--target","wasm32-unknown-unknown"],cwd=base,check=True)
web = base/"bindings/web"
wasm = (base/"target/wasm32-unknown-unknown/release/soundings.wasm").read_bytes()
worker = (web/"sdk.js").read_text().replace("export class","class") + (web/"worker.js").read_text().replace("WASM_BASE64",base64.b64encode(wasm).decode())
dist = base/"dist"
dist.mkdir(exist_ok=True)
notices = (base/"sdk/assets/FONT-LICENSE.txt").read_text()+"\n"+(base/"docs/licenses/RUST-DEPENDENCIES.txt").read_text()
notices += "\n"+(base/"docs/licenses/GDAL.txt").read_text()
notices += "\n"+(base/"docs/licenses/CATALOGUES.txt").read_text()
page = (web/"index.html").read_text().replace("WORKER_SOURCE",worker)
(dist/"Soundings.html").write_text(page.replace("</html>",'<script type="text/plain" id="licenses">'+notices.replace("</script","<\\/script")+"</script></html>"))
