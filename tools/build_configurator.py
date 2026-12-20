"""Build two self-contained, offline Web Serial pages with the Python standard library."""
import base64
import json
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "tools" / "web-configurator"
OUTPUT = ROOT / "build-configurator"


def bundle(page):
    imports = {}

    def module(name):
        key = "rotorrec/" + name
        if key not in imports:
            imports[key] = None
            source = (SOURCE / name).read_text(encoding="utf-8")
            # data: modules have no base URL. Give each local dependency one
            # stable name so the browser shares its classes and state.
            source = re.sub(r"from '\./([\w-]+\.mjs)'", lambda m: "from '" + module(m[1]) + "'", source)
            encoded = base64.b64encode(source.encode("utf-8")).decode("ascii")
            imports[key] = "data:text/javascript;base64," + encoded
        return key

    html = (SOURCE / page).read_text(encoding="utf-8")
    css = (SOURCE / "style.css").read_text(encoding="utf-8")
    html = html.replace('<link rel="stylesheet" href="style.css">', f"<style>{css}</style>")
    script = re.search(r'<script type="module" src="([\w-]+\.mjs)"></script>', html)
    if not script:
        raise ValueError(f"Missing entry module in {page}")
    entry = module(script[1])
    mapping = json.dumps({"imports": imports}, separators=(",", ":"))
    return html.replace(script[0], f'<script type="importmap">{mapping}</script>'
                        f'<script type="module">import "{entry}"</script>')


def main():
    OUTPUT.mkdir(exist_ok=True)
    files = {name: bundle(name) for name in ("index.html", "bf-setup.html")}
    files["LICENSE"] = (ROOT / "LICENSE").read_text(encoding="utf-8")
    files["README.md"] = (
        "# RotorREC offline configurator\n\nExtract the ZIP first. Open index.html in desktop "
        "Chrome or Edge. Keep both HTML files together. No server or installation is required. "
        "This ZIP is a desktop tool and cannot be flashed to a module.\n\n"
        "Remove the propellers and keep the flight controller disarmed. Use its USB port. "
        "After passthrough, disconnect all power, including USB, before restarting the flight controller.\n"
    )
    archive = OUTPUT / "RotorREC-Configurator.zip"
    with ZipFile(archive, "w", compression=ZIP_DEFLATED) as package:
        for name, content in files.items():
            (OUTPUT / name).write_bytes(content.encode("utf-8"))
            package.writestr(name, content)
    print(archive)


if __name__ == "__main__":
    main()
