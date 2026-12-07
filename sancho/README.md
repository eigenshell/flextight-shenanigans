# Sancho

Sancho runs the scanner. It sends the commands and streams the image back line by line to whoever asked. It runs on Linux, on an RP2350 (the Pico 2 W) and in a browser (WebAssembly, on the simulated scanner).

## Folders

| Folder | Contents | Runs on |
|---|---|---|
| `core/` | SCSI conversation, queue, data path; `io_scsi.h`, what Sancho needs of a SCSI driver, and `io_host.h`, the host side the Linux driver and the simulated scanner share | anywhere |
| `api/` | HTTP routes, events, WebSocket | anywhere |
| `setup/` | Wi-Fi setup, microcode store | Pico, fake server |
| `app/` | Sancho itself: start-up, the tick, routing, stop, the scanner, microcode, outputs, TLS, the connection table, the port-80 portal; the setup portal on a scripted radio for the platforms without Wi-Fi (`ftwebd_fake`, the browser) | anywhere |
| `posix/` | the Linux platform: main (`ftwebd`), sockets, files, threads, the SG_IO SCSI driver; a Mac later | Linux |
| `simulated/` | the simulated scanner: answers like the real one, for the tests, `ftwebd_fake` and the browser | Linux, browser |
| `pico/` | the Pico platform (Wi-Fi, USB, flash, the SCSI bus) | RP2350 |
| `browser/` | the browser platform: a worker's scan server (`ftwebd_browser.wasm`), its connections carried over the page bridge, records in memory, threads as fibers, the WASI runtime | browser (wasm) |

Every platform runs the same `app/`: each starts it with `sc_app_start`, calls `sc_app_poll` from its loop and serves its connections through `sc_server` with `sc_app_conn_config()`. A platform supplies only `sc_platform` (clock, log, records, wake, status numbers), `sc_net` (its sockets, or the browser's page-bridge connections), its addresses (`sc_machine_addresses`: a host name and IPv4 addresses; `app/sc_machine_names.c` makes the certificate's names from them), and its flash and threads. It hands the app its TLS server (`sc_app_renew_the_handshakes_of`) and, on Linux, the bytes of a microcode file (`sc_app_import_microcode_if_none_stored`).

## Checks

`make test` runs the checks, and any failure fails the build:

- **layering**: each folder includes only what it may. `app/` is one code for every platform: no preprocessor conditional but its headers' include guards. `posix/`, `pico/` and `browser/` never include `sc_queue.h`, `sc_scan.h` or `sc_window.h`: scan behaviour lives in `app/`.
- **built**: every source file is in its build list, and every listed test runs.
- **contract**: each portable component imports only allowed symbols.
- **check-core**: the core calls only libft's scanner tier.

## Scans

- `sc_run_scan` runs one full scan. Sancho sends every command, and the caller's sinks decide where the data goes (files, RAM, or a socket). Sancho never opens files.
- `sc_scan_window` scans a crop or the standard preview, after checking it against the optics' limits.

## Tasks

`ftwebd` runs each scan as a task on Sancho's queue. A task is checked when added. A task waiting for an answer blocks the queue until answered, timed out, or deleted.

The page reads the scan lines from a fixed ring (128 KiB on Linux, 96 KiB on the Pico). If the page doesn't ack fast enough, the ring fills and the scanner pauses. A page that keeps it waiting more than 1 s (2 s during calibration) fails the scan, on every platform: the scanner finishes its pass with the lines dropped, the task ends `failed` with the reason `page fell behind`, and the scanner takes the next task.

## Tests

`make test` runs each component's tests. The window test compares against captured CDB logs, which aren't in the repo. Without them, it skips that comparison.

`make test` also runs the browser's connections (`browser/net_browser.c`) on the host. `make -C browser test` runs the fiber and WASI runtime tests and `make -C browser` builds the browser's scan server; both need the wasi-sdk and binaryen's `wasm-opt`, and the server an mbedTLS 3.6 source tree (`MBEDTLS_36_DIR`, e.g. the pico-sdk's `lib/mbedtls`), which it compiles to wasm without a clock (`tools/site/deps.sh` installs all three). `node browser/test/test_page_bridge.mjs` checks the page bridge against `posix/ftwebd_fake`; with `wasm` against the browser's scan server (CI's `browser` job).
