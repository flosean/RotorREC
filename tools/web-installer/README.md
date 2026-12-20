# Hosted firmware installer

[Publish configurator](../../.github/workflows/pages.yml) builds the public site on changes to the configurator on main, a stable release, or a manual run on main. Pages uses GitHub Actions. The github-pages environment must permit main and release tags matching `v*.*.*`.

Publish a draft only after uploading both USB packages, both update ZIPs, notices and SHA256SUMS.txt. The build always queries GitHub's latest stable release. It checks the GitHub digests, checksums, partition map and agreement between USB and update images before publishing. If verification fails the previous site stays live. After correcting a release, run **Publish configurator** from main.

To reproduce the build from the repository root with GitHub CLI, Python 3 and Node 24, use an empty output directory.

```sh
npm ci --prefix tools/web-installer --ignore-scripts --no-audit --no-fund
python tools/build_pages.py
ROTORREC_PAGES=build-pages node --test tests/test_online.mjs tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python -m http.server 8000 --bind 127.0.0.1 --directory build-pages
```

The browser uses same-origin HTTPS and verifies each download against the published catalog. This checks integrity and assumes the repository and Pages deployment are trusted. No serial data is sent to the server. The installer uses the [Espressif browser loader](https://github.com/espressif/esptool-js) over native USB Serial/JTAG. A matching chip and capacity cannot identify the PCB. The user must confirm the exact board. Test both physical boards separately before claiming hardware acceptance.
