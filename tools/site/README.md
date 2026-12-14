# tools/site — the Virtual Drum Stack site

Builds the project site into one folder, published as a Claude artifact.

    tools/site/deps.sh --with-apt > deps.env && . ./deps.env
    python3 tools/site/build.py --ref origin/main

`deps.sh` installs what the C build links (Debian packages with
`--with-apt`), the wasi-sdk, the Mbed TLS 3.6 source (`MBEDTLS_36_DIR`:
the scan server builds against 3.6 only, for the host and, without a clock, for
wasm) and binaryen's `wasm-opt` under `$VDS_SITE_DEPS`, and prints the
environment to source.

`build.py` writes the site into `tools/site/out/` (ignored by git) and
prints one JSON line: the output folder, the commit and every file in it.

## What it builds

| View | From |
|---|---|
| Scan client | `scanner/`: `quixote/www` with the scan server and the simulated scanner compiled to WebAssembly (`sancho/browser` target `ftwebd_browser.asyncified.wasm`: the scan server's one app on the browser platform, its threads as fibers). The hub page runs the server in a worker, so it outlives a reload of the scan client frame; the library lives in the browser's private storage. With frames in `film.json` the fake scanner's strip shows those negatives (8-bit RGB PNGs, the artifact's assets, fitted into the 24x36 frames; the preview at 525 ppi averages them down) |
| Comparison | `compare.json`: the same frame with a feature off and on. Images are the artifact's assets, referenced by url, never committed |
| Demo | `playground/`, the scan client's engine (`ftweb.wasm`) in the browser, on `demo_frames` in `film.json` or one of your own DNGs. Those frames are frame DNGs averaged down to 525 ppi, their 16-bit samples kept in 8-bit RGB PNGs, the high bytes above the low bytes |

## Publishing

A daily Claude scheduled task checks out `main`, compares its commit with
the `vds-commit` meta tag of the live page, and when they differ builds the
site and publishes the folder to the artifact. User-facing text says "scan server" and
"scan client"; paths and branch names stay as they are in git.
