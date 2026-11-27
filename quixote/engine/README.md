# ftweb — the web page's engine

Everything the page does with files and pixels, in C on libft's browser
tier (heap and `snprintf`, no files, threads or clocks), compiled to
wasm32 for the browser. The page's JS only moves bytes between the box
(`ftwebd`), this engine and the DOM. The box scans and serves files; it
does no image work.

`ftweb.h` is the API (`ftw_*`): the box's focus fit, `strip.job` (the
preview's job as the base, the box's plan, re-plan a size per frame from
the base, describe with the frame boxes in `strip.png` pixels, write),
`strip.print` (load, emulsion, read and set clicks, write), the streamed
preview (live bar, frames found as it arrives, the strip's print),
each frame's JPEG and DNG written while its window scans, and the
library viewer's re-apply (a frame's JPEG made again from its DNG, a band
of rows at a time, after its SHA-256 is checked).

The page (`quixote/www`) runs it in a worker: `ftweb.js` turns one
message into one call, `make www` puts `ftweb.wasm` beside it.
`ftdev` (`ftdev.c`) is the same engine on files: the page's streamed
preview, JPEGs and DNGs from a scan's `.raw`, `.cal` and `.txt` on a PC,
and the Dmax measured from them (usage in `ftdev.c`).
`tests/test_ftweb.py` drives it and checks the wasm build against
native.

## Build

```
make                    # ftdev (native) + the browser-tier check
make wasm               # ftweb.wasm (the page's, ~210 KB) + ftdev.wasm
make www                # ... and a copy in ../www for the page
```

`make wasm` needs the [wasi-sdk](https://github.com/WebAssembly/wasi-sdk)
(34; set `WASI_SDK`, default `~/.local/opt/wasi-sdk-34.0-x86_64-linux`).
Only libft's browser-tier units link into it (`WEB` in
`libft/sources.mk`, the list libft's purity-web check reads). `ftweb.wasm` imports four
WASI calls from libc's own stdio and clock code (`fd_write`, `fd_close`,
`fd_seek`, `clock_time_get`); the page stubs them.

Run the WASI harness: `node wasi_run.mjs ftdev.wasm <dir> --dng -o
<dir>/out <dir>/strip_win01.raw` (node 22 or later: node 20's V8 crashes
as the wasm memory grows).
