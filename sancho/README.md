# The scan server

The scan server runs the scanner and serves the scan client. It sends the commands and streams the image back line by line to whoever asked. It is one program, the same on every platform: Linux, Windows, the Pico (RP2350) and the browser (a try-it demo on the simulated scanner).

## Folders

| Folder | Contents | Runs on |
|---|---|---|
| `core/` | the SCSI conversation, the task queue, the data path; `io_scsi.h`, what the scan server needs of a SCSI driver, and `io_host.h`, the host side the Linux driver and the simulated scanner share | every platform |
| `api/` | HTTP, the routes, events, WebSocket | every platform |
| `setup/` | the Wi-Fi setup steps and the setup page, the microcode store, records on flash | every platform |
| `holders/` | the holder definitions in `holders/` at the repository root, embedded into the scan server as raw bytes (`embed_holders.py`) | every platform |
| `app/` | the scan server itself: start-up, the tick, routing, stop, the scanner, microcode, outputs, TLS, the connection table, the setup portal | every platform |
| `posix/` | the Linux platform: `main` (`ftwebd`), sockets, files, threads, the SG_IO SCSI driver | Linux |
| `windows/` | the Windows platform: `main` (`ftwebd.exe`), Winsock, files, Win32 threads, the scsiscan.sys SCSI driver FlexColor uses | Windows (32-bit build) |
| `pico/` | the Pico platform: Wi-Fi radio, USB, flash, the SCSI bus | RP2350 |
| `browser/` | the browser platform: a worker's scan server (`ftwebd_browser.wasm`), its connections carried over the page bridge, records in memory, threads as fibers, the WASI runtime | browser (wasm) |
| `simulated/` | the simulated scanner: answers like the real one, for the tests, `ftwebd_simulated` and the browser | Linux, Windows, browser |
| `emulated/` | the emulated scanner: each SCSI command, and the clock, go over the Unix socket in `FTIO_EMU_SOCKET` to a scanner emulator, for `ftwebd_emulated` | Linux |

`core` may include only itself; `api` and `setup` include `core`; `app` includes `core`, `api`, `setup` and `holders`.

A platform holds only the bare minimum the scan server needs on that machine and never decides anything about tasks, scans or the page. It starts the scan server with `sc_app_start`, calls `sc_app_poll` from its loop and serves its connections through `sc_server` with `sc_app_conn_config()`. It supplies:

- `sc_platform`: clock, random bytes, log, records, wake, status numbers;
- `sc_net`: its sockets, or the browser's page-bridge connections;
- its addresses (`sc_machine_addresses`: a host name and IPv4 addresses; `app/sc_machine_names.c` makes the certificate's names from them);
- its flash, its threads and its SCSI driver (`io_scsi.h`);
- whether and how it joins a network: a platform that joins networks itself (the Pico) starts the setup portal with its radio (`sc_portal_start`); without one (Linux, Windows, the browser) `/setup` says the system manages the network.

It hands the app its TLS server (`sc_app_renew_the_handshakes_of`) and, on Linux and Windows, the bytes of a microcode file (`sc_app_import_microcode_if_none_stored`).

## Checks

`make test` runs the checks, and any failure fails the build:

- **layering**: each folder includes only what it may. `app/` is one code for every platform: no preprocessor conditional but its headers' include guards. `posix/`, `pico/`, `browser/` and `windows/` include only `sc_app.h`, `sc_platform.h`, `sc_net.h`, `sc_tls.h`, `io_scsi.h` and their own folder; the exceptions left are listed in `test/platform_baseline.txt`, with each platform's line count, and may only shrink.
- **built**: every source file is in its build list, and every listed test runs.
- **contract**: each portable component imports only allowed symbols.
- **check-core**: the core calls only libft's scanner tier.

## Scans

- `sc_run_scan` runs one full scan. The scan server sends every command, and the caller's sinks decide where the data goes (files, RAM, or a socket). The core never opens files.
- `sc_scan_window` scans a crop or the preview, after checking it against the optics' limits.

## Tasks

The scan server runs each scan or preview as a task on its queue. A task is checked when added. A task waiting for an answer blocks the queue until answered, timed out, or deleted.

The page reads the scan lines from a fixed ring (128 KiB on Linux and Windows, 96 KiB on the Pico). If the page doesn't ack fast enough, the ring fills and the scanner pauses. A page that keeps it waiting more than 1 s (2 s during calibration) fails the scan, on every platform: the scanner finishes its pass with the lines dropped, the task ends `failed` with the reason `page fell behind`, and the scanner takes the next task.

## Tests

`make test` runs each component's tests. The window test compares against captured CDB logs, which aren't in the repo. Without them, it skips that comparison.

`make test` also runs the browser's connections (`browser/net_browser.c`) on the host. `make -C browser test` runs the fiber and WASI runtime tests and `make -C browser` builds the browser's scan server; both need the wasi-sdk and binaryen's `wasm-opt`, and the server an mbedTLS 3.6 source tree (`MBEDTLS_36_DIR`, e.g. the pico-sdk's `lib/mbedtls`), which it compiles to wasm without a clock (`tools/site/deps.sh` installs all three). `node browser/test/test_page_bridge.mjs` checks the page bridge against `posix/ftwebd_simulated`, the scan server on the simulated scanner; with `wasm` against the browser's scan server (CI's `browser` job).

`make -C windows` cross-builds `ftwebd.exe` and `ftwebd_simulated.exe` with mingw-w64 (`windows/README.md`); CI's `windows` job builds both and fails on any warning.
