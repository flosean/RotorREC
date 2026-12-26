"""Build the public site from a GitHub latest-release response and its verified assets."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "tools/web-configurator"
INSTALL = ROOT / "tools/web-installer"
REPO = "flosean/QuadREC"


def check(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def package_prefix(version):
    # Older release assets keep their original filenames after the repo rename.
    name = "RotorREC" if tuple(map(int, version.split("."))) <= (1, 5, 0) else "QuadREC"
    return f"{name}-{version}-"


def fetch_assets(release, folder, download):
    tag = release["tag_name"]
    check(re.fullmatch(r"v(?:0|[1-9]\d{0,5})(?:\.(?:0|[1-9]\d{0,5})){2}", tag) and
          release["draft"] is False and release["prerelease"] is False and
          release["html_url"] == f"https://github.com/{REPO}/releases/tag/{tag}",
          "Expected a published stable QuadREC release")
    version = tag[1:]
    prefix = package_prefix(version)
    names = [prefix + chip + "-" + kind + ".zip" for chip in ("c3", "c6") for kind in ("usb", "update")]
    names.extend([prefix + "notices.zip", "SHA256SUMS.txt"])
    if download:
        subprocess.run(["gh", "release", "download", tag, "-R", REPO, "-D", str(folder)] +
                       [arg for name in names for arg in ("-p", name)], check=True)
    files = {}
    for name in names:
        asset, = [a for a in release["assets"] if a["name"] == name]
        data = (folder / name).read_bytes()
        check(asset["state"] == "uploaded" and 0 < len(data) == asset["size"] <= 16_777_216 and
              asset["digest"] == "sha256:" + sha(data), "Release digest mismatch: " + name)
        files[name] = data
    lines = files["SHA256SUMS.txt"].decode("ascii").splitlines()
    for name in names[:-1]:
        check(lines.count(sha(files[name]) + "  " + name) == 1, "Release checksum mismatch: " + name)
    return version, files


def entry(archive, name, limit):
    item, = [i for i in archive.infolist() if i.filename == name]
    check(0 < item.file_size <= limit, "Unexpected size: " + name)
    return archive.read(item)


def check_table(table, capacity):
    parts = [(1, 2, 0x9000, 0x6000, b"nvs"), (1, 0, 0xf000, 0x2000, b"otadata"),
             (0, 16, 0x20000, capacity, b"ota_0"), (0, 17, 0x20000 + capacity, capacity, b"ota_1")]
    header = b"".join(struct.pack("<HBBII16sI", 0x50aa, *p, 0) for p in parts)
    trailer = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(header, usedforsecurity=False).digest()
    check(table == (header + trailer).ljust(0xc00, b"\xff"), "Unexpected partition layout")


def publish_board(files, version, chip, chip_id, size, destination):
    folder = destination / version / chip
    folder.mkdir(parents=True)
    prefix = package_prefix(version) + chip + "-"
    board = "rotorrec_esp32" + chip
    capacity = (size * 1024 * 1024 - 0x20000) // 2
    update = files[prefix + "update.zip"]
    with ZipFile(io.BytesIO(update)) as archive:
        check(sorted(archive.namelist()) == ["app.bin", "manifest.json"], "Unexpected update contents")
        app = entry(archive, "app.bin", capacity)
        manifest = json.loads(entry(archive, "manifest.json", 4096))
        # Protocol v1 and existing offline updaters require the original product ID.
        expected = dict(product="RotorREC", board=board, version=version, protocol=1, layout=1, size=len(app),
                        sha256=sha(app), elf_sha256=app[176:208].hex())
        check(manifest == expected and app[48:80].split(b"\0")[0] == version.encode() and
              app[80:112].split(b"\0")[0] == board.encode(), "Application identity mismatch")
    with ZipFile(io.BytesIO(files[prefix + "usb.zip"])) as archive:
        offsets = {"bootloader/bootloader.bin": 0, "partition_table/partition-table.bin": 0x8000,
                   "ota_data_initial.bin": 0xf000, board + ".bin": 0x20000}
        args = entry(archive, "flash_args", 2048).decode("ascii").split()
        check(args[:6] == ["--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", f"{size}MB"] and
              len(args) == 14 and {name: int(addr, 0) for addr, name in zip(args[6::2], args[7::2])} == offsets,
              "Unexpected USB flash arguments")
        boot = entry(archive, "bootloader/bootloader.bin", 0x8000)
        table = entry(archive, "partition_table/partition-table.bin", 0x1000)
        ota = entry(archive, "ota_data_initial.bin", 0x2000)
        check(app == entry(archive, board + ".bin", capacity), "Installer and update images differ")
        check(ota == b"\xff" * 0x2000, "Invalid initial OTA data")
        check_table(table, capacity)
    for image in [app, boot]:
        check(len(image) >= 64 and len(image) % 4 == 0 and image[0] == 0xe9 and
              int.from_bytes(image[12:14], "little") == chip_id and image[23] == 1 and
              hashlib.sha256(image[:-32]).digest() == image[-32:], "Invalid ESP32 image")
    # esptool encodes 80 MHz as 0xf on C3 and 0x0 on C6.
    check(boot[2:4] == bytes([2, 0x2f if size == 4 else 0x30]), "Unexpected flash size or mode")
    result = {"elf_sha256": expected["elf_sha256"]}
    for name, data in [("bootloader.bin", boot), ("partitions.bin", table), ("otadata.bin", ota),
                       ("app.bin", app), ("update.zip", update)]:
        # SHA-256 validates downloads. The ESP ROM/stub uses MD5 for flash readback.
        result[name] = {"size": len(data), "sha256": sha(data),
                        "md5": hashlib.md5(data, usedforsecurity=False).hexdigest()}
        if name != "app.bin":
            (folder / name).write_bytes(data)
    return board, result


def read(file):
    return file.read_text(encoding="utf-8")


def render_site(out):
    shutil.copyfile(ROOT / "LICENSE", out / "LICENSE")
    for src, names in [(WEB, "app.mjs bf-setup-app.mjs bf-setup.mjs aux-detection.mjs protocol.mjs serial.mjs http.mjs sha256.mjs setup.mjs"),
                       (INSTALL, "online.mjs release.mjs flash.mjs install.mjs site.css")]:
        dest = out / src.name
        dest.mkdir()
        for name in names.split():
            shutil.copyfile(src / name, dest / name)
    vendor = INSTALL / "node_modules"
    shutil.copyfile(vendor / "esptool-js/bundle.js", out / "web-installer/esptool.js")
    notices = ["Espressif esptool-js 0.7.1, Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd."]
    for dep in ["esptool-js/LICENSE", "atob-lite/LICENSE.md", "pako/LICENSE"]:
        notices.extend([dep, read(vendor / dep)])
    (out / "web-installer/licenses.txt").write_text("\n\n".join(notices), encoding="utf8")
    shutil.copyfile(WEB / "style.css", out / "style.css")

    def save(name, html):
        html = html.replace("</head>", '<link rel="stylesheet" href="web-installer/site.css">\n</head>')
        (out / name).write_text(html, encoding="utf8")

    index = read(WEB / "index.html")
    for marker, replacement in [
        ('src="app.mjs"', 'src="web-installer/online.mjs"'),
        ('href="README.md"', 'href="guide.html"'),
        ('First installation or reconnecting?', 'Wiring and reconnection help'),
        ('<details id="first-use">', read(INSTALL / "link.html") + '<details id="first-use">'),
        ('<div class="status-row">', '<a id="available" href="#firmware-section" hidden></a><div class="status-row">'),
        ('<label class="file-picker">', read(INSTALL / "firmware.html") +
         '<details id="local-package"><summary>Choose a local ZIP</summary><label class="file-picker">'),
        ('<button id="flash" class="primary" disabled>Start update</button>',
         '<button id="flash" class="primary" disabled>Install local update</button></div></details><div class="actions">'),
    ]:
        check(index.count(marker) == 1, "Configurator markup changed: " + marker)
        index = index.replace(marker, replacement)
    save("index.html", index)
    bf = read(WEB / "bf-setup.html").replace('src="bf-setup-app.mjs"', 'src="web-configurator/bf-setup-app.mjs"')
    save("bf-setup.html", bf)
    header = bf.split('<main id="main"')[0]
    for page, title, script in [("guide", "User guide", ""),
                                ("install", "Install firmware", '<script type="module" src="web-installer/install.mjs"></script>')]:
        head = header.replace('Betaflight AUX and OSD setup', title).replace(
            '<script type="module" src="web-configurator/bf-setup-app.mjs"></script>', script)
        if page == "install":
            head = head.replace('<body class="betaflight">', '<body class="betaflight" id="install-page">')
        save(page + ".html", head + read(INSTALL / (page + ".html")))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--release", type=Path, help="Local GitHub release metadata for testing")
    parser.add_argument("--assets", type=Path, help="Directory of downloaded release files for testing")
    parser.add_argument("--out", type=Path, default=ROOT / "build-pages")
    options = parser.parse_args()
    check(bool(options.release) == bool(options.assets), "Supply both local sources or neither")
    release = json.loads(options.release.read_bytes() if options.release else subprocess.check_output(
        ["gh", "api", f"repos/{REPO}/releases/latest"]))
    with tempfile.TemporaryDirectory() as tmp:
        version, files = fetch_assets(release, options.assets or Path(tmp), not options.assets)
    out = options.out
    out.mkdir(parents=True, exist_ok=True)
    check(not any(out.iterdir()), "Choose an empty output directory")
    manifest = {"schema": 1, "version": version, "boards": {}}
    fw = out / "firmware"
    for chip, chip_id, size in [("c3", 5, 4), ("c6", 13, 8)]:
        board, result = publish_board(files, version, chip, chip_id, size, fw)
        manifest["boards"][board] = result
    (fw / "latest.json").write_text(json.dumps(manifest), encoding="utf8")
    (fw / "notices.zip").write_bytes(files[package_prefix(version) + "notices.zip"])
    render_site(out)
    print(f"Verified and staged QuadREC {version} for C3 and C6")


if __name__ == "__main__":
    main()
