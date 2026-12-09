# qx — the scan client from a command line

`qx` drives the scan server through the same HTTP API the page uses
(`sancho/posix/README.md`, "API"), so a script can do what the page does.
It never reaches the scanner any other way: no scan server code, no SCSI
(`quixote/sancho-only-over-http.sh` checks it). Issue #161, phases 1
to 4: status, watch, stop, a library, a whole scan without a focus probe,
and developing a kept spool again.

```
make -C quixote/cli            # ./qx (needs mbedTLS 3.6, as ftwebd does)
qx --sancho https://scanner.local:8080 status
qx watch                       # address from SANCHO_URL
qx --take-over stop 7          # stop task 7, taking control from a page
qx stop --queued --json        # drop the queued tasks, a JSON line out
qx library init ~/Film         # a library the page opens too
QX_LIBRARY=~/Film qx scan --emulsion generic-neg --ppi 3200 --frames 1-4,6
QX_LIBRARY=~/Film qx develop ~/.cache/qx/spool/2026-12-09_001/w01.02_h1a2b3c4d@7.3.rec
```

| command | API | |
|---|---|---|
| `status` | `GET /api/status` | the version |
| `watch` | `GET /api/tasks/events` | the queue, session and line events as they come, until Ctrl-C; a viewer, no session |
| `stop [ID]` | `POST /api/session`, `DELETE /api/tasks/ID`, `DELETE /api/session` | task ID, or every running or waiting task |
| `stop --queued` | `DELETE /api/tasks?state=queued` | the queued tasks |
| `library init DIR` | none | `library.json` and `scans/`, as the page makes them |
| `scan --preview-only` | `POST /api/session`, `GET /api/tasks`, `POST /api/tasks`, `/api/data`, `DELETE /api/session` | a new scan: its preview, the frames found, `scans/<id>/scan.json` |
| `scan` | as above, plus `GET /api/focusmap`, `GET /api/focusmap/status`, `DELETE /api/tasks/ID` | the preview, then each window's frames: `raw/*.dng`, `out/*.jpg`, `out/thumbs/`, `raw/strip.dng`, `scan.json` with its job and frames |
| `develop SPOOL` | none | a kept window spool's frames written into its scan again |

`scan` checks `--holder` (`auto` by default), `--emulsion` and `--ppi`
against the engine's lists, claims control, keeps the session alive on
the controller event stream, refuses a busy scanner, names the scan and
writes `scan.json` as the page does, posts the preview, then streams it.
A reader thread takes the data socket's records, appends each to a spool
file (`$XDG_CACHE_HOME/qx/spool/<scan>/<name>@<boot>.<task>.rec`, else
`~/.cache`) and acks it once written; the engine reads the spool behind
it, so a slow engine never makes the scan server wait. The preview's
frames go to stdout (`frame` events with `--json`), what was detected
and the holder into `scan.json`. The spool is deleted at the end unless `--keep-spool`.
Ctrl-C deletes the task and releases control.

Without `--preview-only` the preview holds the scanner's place
(`then: wait`) and the scan goes on as the page's does, every rule asked
of the engine: `raw/strip.dng`, the job (`--frames`, `all` by default,
confirmed; `--fastest` or `--most-dmax`; `--job FILE` for splits, merges
and boxes, in the job text `scan.json`'s `detected` holds), the queue's
tasks posted as the page posts them (a full queue says so and stops
there), then one data socket reads the tasks in turn, each into its own
spool, while the engine writes each frame's DNG and, unless `--no-jpeg`,
its JPEG and thumb. A spool is deleted once its frames are written, kept
(and said) when one failed or with `--keep-spool`. Exit 0 when every
frame asked for was written, else 1. A frame that needs a focus probe is
refused: scan it from the page for now.

`develop SPOOL` writes a kept window spool's frames that `scan.json` does
not have yet, from the preview spool kept beside it, the scan's job and
its print; nothing goes to the scanner.

`stop` and `scan` hold a session for as long as they run: each claims
control (409: another page or client is in control, exit 3, unless
`--take-over`, which ends that one's job as the page's Take over does),
and releases it at the end, on Ctrl-C and on SIGTERM too; while a stopped task winds down it asks
again (each request keeps the session alive) for up to 10 s.

`--json` writes one event per line on stdout (`{"event":"queue","id":12,
"data":{...}}`, `{"event":"stop","id":7,"was":"stopping"}`); what `qx` is
doing goes to stderr. Exit codes: 0 done, 1 failed, 2 bad command line, 3
another page or client is in control, 4 the scan server unreachable or its
certificate refused.

## Trust

The scan server's certificate is self-signed. The first connection to a host keeps
the certificate's SHA-256 in `$XDG_CONFIG_HOME/qx/known_sanchos` (else
`~/.config/qx/known_sanchos`), one `host sha256` line per host; a
different certificate later is refused (exit 4). `--fingerprint SHA`
trusts only that certificate (hex, colons allowed) and keeps it, e.g.
after the scan server made a new one. `http://` is refused unless `--no-tls` says
it is meant (ftwebd_simulated, tests).

## Parts

`qx_cli_http` (HTTP/1.1 replies: length, chunked, until close) and
`qx_cli_sse` (the event stream) read bytes as they come, in any split;
`qx_cli_address`, `qx_cli_trust`, `qx_cli_connection` (TCP and mbedTLS),
`qx_cli_client` (requests over one kept connection), `qx_cli_session`.
`qx_cli_websocket` (RFC 6455 frames, handshake) and `qx_cli_record`
(the data socket's records) read in any split too; `qx_cli_data` is the
reader thread, `qx_cli_spool` the hand-off, `qx_cli_replay` reads a spool
behind it, `qx_cli_part` takes a task's records apart, `qx_cli_preview`
feeds the engine (`ftweb.c` and the `qx_*` modules, linked natively, CPU
only) the preview and `qx_cli_writer` a window's frames;
`qx_cli_scan_file` keeps `scan.json`, `qx_cli_frames` sets up the job,
`qx_cli_tasks` posts the tasks, `qx_cli_engine` asks the engine's rules,
and `qx_cli_library`, `qx_cli_scan` and `qx_cli_develop` do the rest. `make test` runs the
readers' tests under whatever `CFLAGS` gives (CI: the sanitizers);
`tests/test_cli.py` runs `qx` against ftwebd_simulated.
