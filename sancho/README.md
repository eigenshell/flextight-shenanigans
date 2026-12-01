## Sancho

** Sancho is the handler, the arbiter, the MIM **
** Sancho tells the scanner what to do, and returns an image
line by line to whoever called it. **

** Sacho is lightweight, so it can run on a RP2350 **

## Layout: one folder per component

Where a file sits says what it is and where it runs. Only the Makefile,
`sources.mk` and this README sit at the top.

| Folder | What | Runs on |
|--------|------|---------|
| `core/` | the scanner core: the SCSI conversation, the queue, the data path; the platform seams' headers (`sc_thread.h`, `sc_flash.h`) | anywhere (Linux, the Pico) |
| `posix/` | `sc_thread.h` on pthreads | Linux (ft, ftwebd) |
| `api/` | the HTTP API core: routes, replies, events, WebSocket | anywhere (ftwebd, the Pico) |
| `setup/` | the Wi-Fi setup and the microcode step, their pages (`portal/`) | the Pico, ftwebd_fake |
| `update/` | Sancho's own update | the Pico, ftwebd_fake |
| `server/` | ftwebd | Linux |
| `pico/` | the Pico firmware | RP2350 |

`libsancho.a` is core + posix + api. Each component's tests sit in its
own `test/`; `test/` here holds the checks across components. `make`
runs them, and fails on any break:

- `layering` (`test/layering.sh`): only the Makefile, `sources.mk`,
  this README and the folders above (and `test/`, `build/`) at the top. Core
  includes only core; posix, api, setup and update core; server and
  pico those four, pico also server's `outputs.h`; of libft and ftio
  each only the parts it may. No two headers share a name, nor one
  with libft's or ftio's.
- `built` (`test/built.sh`): every `.c` in a folder (and its `test/`)
  is in that component's build lists (this Makefile, `sources.mk`,
  `server/Makefile`, `pico/CMakeLists.txt`), every file listed is
  there, and `make test` runs every test listed.
- `contract` (`test/contract.sh`, `purity-core` its old name): what
  each portable component's objects may import, by nm. All follow
  libft's scanner tier rules (no heap, files, stdio streams, clock or
  exit: the RP2350 is bare metal); past them core only its seams
  (`io_scsi.h`, `sc_thread.h`) and `snprintf`; api those, `strchr`,
  `strtoull` and mbedTLS; setup nothing; update `strchr` and mbedTLS's
  PSA; posix pthreads and `clock_gettime`, and it defines only what
  `sc_thread.h` declares. server and pico are platforms: layering only.
- `check-core`: libsancho calls only libft's scanner tier.

Each check also rejects a deliberately bad sample: `test/bad_tree/` (a
tree for layering and built), `test/bad/` (objects for contract).

## One scan: `sc_run_scan` (sc_run.h)

`sc_run_scan(request, sinks, result, message)` runs one whole scan the way
FlexColor does it: page burst, Faul Pixs table, scan descriptor, hold,
200 + 50 calibration lines, start line, image lines, end descriptor x2.
Sancho sends every command; the data goes to the caller's sinks (one
function per step, with a context pointer), so the caller decides where
it lands: files (ft), RAM, a socket. Sancho opens no files and prints
nothing; its messages go to `message`.

FlexColor's captured scan setups live in `sc_run.c`
(`sc_copy_scan_template`).

## One window: `sc_scan_window` (sc_window.h)

A window in micrometres at a ppi and bin, with a focus offset, is
checked against the optics' limits (`sc_plan_window`) and turned into
descriptor fields with integer arithmetic only, then scanned as a crop.
`sc_scan_preview` is the standard whole-holder preview. `ft crop` and
`ft scan preview1000|1500` send their mm windows through
`sc_scan_fields`, the same construction.

## Tasks: the queue (sc_queue.h)

`ftwebd` runs every scan as a task of Sancho's queue, on one executor
thread: a preview, or a share window at a focus offset or
after a focus sweep the caller scores and answers. A task is checked
when it is added, before anything moves; a `waiting` task holds the
queue's head until answered, timed out or deleted. Beside it:
`sc_ledger.h` (the last 4 ended tasks, 16 bytes each, in RAM only),
`sc_session.h` (one controller at a time; a controller gone during a job
ends the job) and `sc_thread.h` (the lock and thread seam, pthreads
here). No lock is taken while another is held, except the few named
`SC_LOCK_MAY_NEST_UNDER_SCANNER` under the scanner's own lock (ftwebd's
`scanner.c`). Each test and `ftwebd_fake` link `posix/sc_thread_checked.o`
(`SC_LOCK_CHECKS`), which checks that rule on every take and aborts naming
both locks; a sanitizer build (`-fsanitize` in `CFLAGS`) compiles the check
into `libsancho.a` too. Plain builds and the Pico leave it out.
Sancho keeps no scan file: a task's lines go to the page through
`sc_data.h`, a fixed 256 KiB ring of records (the wire is at its top)
that the page acks; a full ring holds the scan, so the scanner pauses.

## Tests

`make test` runs each component's tests (core, api, setup, update), among
them `core/test/test_window` on ftio's scripted fake scanner. `test_window` also
compares the fake's CDB log for four scans with logs captured from `ft`;
those logs are not in the repository: it reads them from `SC_FIXTURES`
and skips that comparison (`SKIP: no CDB fixture ...`) when one is
missing.
