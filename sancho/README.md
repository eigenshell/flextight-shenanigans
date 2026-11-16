## Sancho

** Sancho is the handler, the arbiter, the MIM **
** Sancho tells the scanner what to do, and returns an image
line by line to whoever called it. **

** Sacho is lightweight, so it can run on a RP2350 **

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
thread: a preview, or a share or archive window at a focus offset or
after a focus sweep the caller scores and answers. A task is checked
when it is added, before anything moves; a `waiting` task holds the
queue's head until answered, timed out or deleted. Beside it:
`sc_ledger.h` (one line per ended task and job, stats added later),
`sc_session.h` (one controller at a time; a controller gone during a job
ends the job) and `sc_thread.h` (threads on POSIX and Win32). These
units are in `libsancho.a` only (`SANCHO_HOST_UNITS` in `sources.mk`):
`ft` links no threads.
An archive task streams to one DNG per frame (`sc_flatfield`, `sc_dng`,
`sc_archive`), to `--archive` or by WebDAV (`sc_webdav` over the
`sc_net.h` seam, the saved connections parsed by `sc_target`; the old
`target.txt` is imported once as connection `default`); ftwebd supplies
the transport (`server/net.c`, mbedTLS: `libmbedtls-dev` on Debian).
Every other task keeps no file: its lines go to the page through
`sc_data.h`, a fixed 256 KiB ring of records (the wire is at its top)
that the page acks; a full ring holds the scan, so the scanner pauses.
Google Drive and Proton Drive are reached through a user-run WebDAV
bridge (for example `rclone serve webdav`, server/README.md): no
provider SDK or OAuth lives in Sancho.

## Tests

`make test` runs the queue's, the ledger's and the session's tests and
`test/test_window` on ftio's scripted fake scanner. `test_window` also
compares the fake's CDB log for four scans with logs captured from `ft`;
those logs are not in the repository: it reads them from `SC_FIXTURES`
and skips that comparison (`SKIP: no CDB fixture ...`) when one is
missing.
