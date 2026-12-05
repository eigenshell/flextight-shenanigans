# tools/site — the Virtual Drum Stack site

Builds the project site into one folder, published as a Claude artifact
(the "VDS Roadmap" artifact; its roadmap data lives in that artifact's own
database, not in the repo).

    tools/site/deps.sh --with-apt > deps.env && . ./deps.env
    python3 tools/site/build.py --ref origin/main

`deps.sh` installs what the C build links (Debian packages with
`--with-apt`), the wasi-sdk, Mbed TLS 3 for the host and for wasm
(distributions ship 2.x, which the scan server's TLS code no longer builds
against) and binaryen's `wasm-opt` under `$VDS_SITE_DEPS`, and prints the
environment to source.

`build.py` writes the site into `tools/site/out/` (ignored by git) and
prints one JSON line: the output folder, the commit and every file in it.

## What it builds

| View | From |
|---|---|
| Scan client | `scanner/`: `quixote/www` with the scan server and ftio's fake scanner compiled to WebAssembly (`sancho/server` target `ftwebd_browser.asyncified.wasm`, fibers from `sancho/browser`). The hub page runs the server in a worker, so it outlives a reload of the scan client frame; the library lives in the browser's private storage |
| Comparison | `compare.json`: the same frame with a feature off and on, cut into cells of an asset image. Images are the artifact's assets, referenced by url, never committed |
| Demo | `playground/`, the scan client's engine (`ftweb.wasm`) in the browser, on a generated test strip or one of your own DNGs |
| Roadmap | `roadmap.js`, reading and writing the artifact's database (items, decisions, areas) |
| Code atlas | `tools/archmap/build.py`, with dagre from npm checked against the atlas workflow's sha256 |

## Publishing

A daily Claude scheduled task checks out `main`, compares its commit with
the `vds-commit` meta tag of the live page, and when they differ builds the
site, publishes the folder to the artifact, and brings the roadmap's items
up to date with the merges since. User-facing text says "scan server" and
"scan client"; paths and branch names stay as they are in git.
