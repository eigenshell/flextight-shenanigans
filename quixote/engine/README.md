# ftweb — the web page's engine

The browser engine is C compiled to wasm. It does all the image
work. The page's JS only passes bytes between the scan server, the engine
and the DOM. The scan server never touches pixels.

- `quixote/engine/ftweb.h`: the API (`ftw_*`).
- `quixote/www`: runs the engine in a worker. `make www` builds `ftweb.wasm`.
- ftdev.c: the same engine on files, for a PC.
- tests/test_ftweb.py: tests the engine and checks the wasm build against native.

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
