# Sancho

Sancho runs the scanner. It sends the commands and streams the image back line by line to whoever asked. It runs on Linux and on an RP2350 (the Pico 2 W).

## Folders

| Folder | Contents | Runs on |
|---|---|---|
| `core/` | SCSI conversation, queue, data path | anywhere |
| `posix/` | threads on pthreads | Linux |
| `api/` | HTTP routes, events, WebSocket | anywhere |
| `setup/` | Wi-Fi setup, microcode store | Pico, fake server |
| `update/` | Sancho's own update | Pico, fake server |
| `app/` | what the scanner does for both servers | anywhere |
| `server/` | ftwebd | Linux |
| `pico/` | Pico firmware | RP2350 |

## Checks

`make test` runs the checks, and any failure fails the build:

- **layering**: each folder includes only what it may. `app/` is one code for every platform: no preprocessor conditional but its headers' include guards.
- **built**: every source file is in its build list, and every listed test runs.
- **contract**: each portable component imports only allowed symbols.
- **check-core**: the core calls only libft's scanner tier.

## Scans

- `sc_run_scan` runs one full scan. Sancho sends every command, and the caller's sinks decide where the data goes (files, RAM, or a socket). Sancho never opens files.
- `sc_scan_window` scans a crop or the standard preview, after checking it against the optics' limits.

## Tasks

`ftwebd` runs each scan as a task on Sancho's queue. A task is checked when added. A task waiting for an answer blocks the queue until answered, timed out, or deleted.

The page reads the scan lines from a fixed 256 KiB ring. If the page doesn't ack fast enough, the ring fills and the scanner pauses.

## Tests

`make test` runs each component's tests. The window test compares against captured CDB logs, which aren't in the repo. Without them, it skips that comparison.
