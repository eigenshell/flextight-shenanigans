# qx — the scan client from a command line

`qx` drives the scan server through the same HTTP API the page uses
(`sancho/posix/README.md`, "API"), so a script can do what the page does.
It never reaches the scanner any other way: no scan server code, no SCSI
(`quixote/sancho-only-over-http.sh` checks it). Issue #161, phases 1
to 4: status, watch, stop, a library, a whole scan and developing a
kept spool again; from phase 5 the focus probe, the focus map, Dmax and
the Library's commands: `ls`, `render`, `rm`, `print` and `look`;
phase 6 a raw window (`scan --window`); phase 7 dust removal on the GPU
(`dust`, and in `scan`, `render`, `print` and `look`); phase 8 the
scanner's microcode (`microcode`) and the scan server's Wi-Fi setup
(`setup wifi`).

```
make -C quixote/cli            # ./qx (needs mbedTLS 3.6, as ftwebd does)
make -C quixote/cli WGPU_NATIVE_DIR=$HOME/.local/opt/wgpu-native-v29.0.1.1  # with dust removal
qx --sancho https://scanner.local:8080 status
qx watch                       # address from SANCHO_URL
qx --take-over stop 7          # stop task 7, taking control from a page
qx stop --queued --json        # drop the queued tasks, a JSON line out
qx library init ~/Film         # a library the page opens too
QX_LIBRARY=~/Film qx scan --emulsion generic-neg --ppi 3200 --frames 1-4,6
QX_UNTESTED=probe-focus QX_LIBRARY=~/Film qx scan --emulsion generic-neg --ppi 3200 --probe-focus
qx focusmap get > map.txt      # the scanner's focus map
QX_LIBRARY=~/Film qx develop ~/.cache/qx/spool/2026-12-09_001.preview1/w01.02_h1a2b3c4d@7.3.rec
QX_LIBRARY=~/Film qx ls
QX_LIBRARY=~/Film qx print 2026-12-09_001 --frame 3 --clicks 3,0,-3,0 --rotate 90
QX_LIBRARY=~/Film qx print 2026-12-09_001 --frame 3 --tone 15,30,0,0
QX_LIBRARY=~/Film qx look 2026-12-09_001 --frame 3 --compare /tmp/look
QX_LIBRARY=~/Film qx dust 2026-12-09_001 --frame 3
qx microcode status            # the scanner's microcode
QX_UNTESTED=microcode-send qx microcode send ~/FlexColor/Firmware/MICROCOD.3XX
QX_UNTESTED=setup-wifi qx setup wifi                  # on the scan server's own Wi-Fi: its networks
QX_UNTESTED=setup-wifi qx setup wifi --ssid MyNetwork # asks the password, joins, says the address
```

| command | API | |
|---|---|---|
| `status` | `GET /api/status` | the version |
| `watch` | `GET /api/tasks/events` | the queue, session and line events as they come, until Ctrl-C; a viewer, no session |
| `stop [ID]` | `POST /api/session`, `DELETE /api/tasks/ID`, `DELETE /api/session` | task ID, or every running or waiting task |
| `stop --queued` | `DELETE /api/tasks?state=queued` | the queued tasks |
| `library init DIR` | none | `library.json` and `scans/`, as the page makes them |
| `scan --preview-only` | `POST /api/session`, `GET /api/tasks`, `POST /api/tasks`, `/api/data`, `DELETE /api/session` | a new scan: its preview, the frames found, `scans/<folder>/preview1.json` |
| `scan` | as above, plus `GET /api/focusmap`, `GET /api/focusmap/status`, `PUT /api/focusmap`, `PUT /api/dmax.txt`, `GET /api/faulty.txt`, `GET\|PUT /api/darklevels`, `PUT /api/tasks/ID/focus`, `DELETE /api/tasks/ID` | the preview, then each window's frames: `raw/1_*.dng`, `out/1_*.jpg`, `out/thumbs/`, `raw/preview1.dng` (the whole preview the scanner sent), `preview1.json` with its job, frames and focus |
| `scan --window x,y,w,h --ppi N --holder H` | `POST /api/session`, `GET /api/tasks`, `POST /api/tasks`, `/api/data`, `GET /api/faulty.txt`, `GET\|PUT /api/darklevels`, `DELETE /api/session` | one raw window: its spool and `window-<date>-<time>.dng` in the current folder (untested: see #258) |
| `focusmap get` | `POST /api/session`, `GET /api/focusmap`, `DELETE /api/session` | the scanner's focus map, as it holds it |
| `focusmap put FILE` | `POST /api/session`, `PUT /api/focusmap`, `DELETE /api/session` | FILE's focus map lines merged into the scanner's (untested: see #258) |
| `faulty get` | `POST /api/session`, `GET /api/faulty.txt`, `DELETE /api/session` | the faulty CCD pixels the scan server repairs beside the scanner's own |
| `faulty put FILE` | `POST /api/session`, `PUT /api/faulty.txt`, `DELETE /api/session` | FILE stored in their place; an empty FILE clears them |
| `log FILE` | none | a scan log (`scan.log` in a scan folder) read by the engine, one JSON line for each log line; a log cut off or malformed at its end is printed up to its last whole line, then `{"end":"cut_off"}` or `{"end":"malformed"}`, exit 0; a file that is no scan log is refused, exit 1 |
| `develop SPOOL [--faulty FILE]` | none | a kept window spool's frames written into its scan again, on the holders in `holders.json` beside the spool (`scan` keeps the scan server's `GET /api/holders` there; for a spool kept before that, save it there by hand) |
| `ls` | none | the library's scan folders, newest first, a line per preview, each frame with its state, ppi and pixels |
| `render SCAN [--frame N]` | none | the JPEG and thumb of each frame that has none, or of frame N again |
| `rm SCAN` | `GET /api/tasks` when a scanner is named | the scan's whole folder with all its previews, as the page's Delete scan removes it |
| `print SCAN` | none | the print changed as the scan screen changes it, then the frame (or every scanned frame) rendered again |
| `look SCAN --frame N` | none | the Library editor's choices for the frame, changed and kept; `--compare DIR` its looks |
| `dust SCAN [--frame N]` | none | dust removal on for frame N (or every scanned frame) and each JPEG made without it rendered again |
| `microcode status` | `GET /setup/microcode` | the scanner's microcode and whether it waits for one; a viewer, no session |
| `microcode send FILE` | `POST /api/session`, `POST /setup/microcode`, `GET /setup/microcode`, `DELETE /api/session` | FILE checked as the page checks it, handed over, and the scanner's upload waited for (untested: see #258) |
| `setup wifi [--ssid S]` | `GET /setup/status`, `POST`/`GET /setup/scan`, `POST /setup/join`, `POST /setup/done` | the networks the scan server sees, or S joined and the handoff (untested: see #258) |

## Untested on a scanner

What has not run on a real scanner yet is refused, so it never runs by
accident: `scan --probe-focus`, `scan --window`, `microcode send`,
`setup wifi` and `focusmap put` (untested: see #258) exit 2 with `qx:
--probe-focus is not yet tested on a scanner: see #258`, before any
session or request. A bench run names each one it means in
`QX_UNTESTED`, comma-separated (`QX_UNTESTED=probe-focus,window`;
`microcode-send`, `setup-wifi`, `focusmap-put`; no wildcard), and `qx`
says on stderr that it runs an untested feature. Issue #258 lists each
one's bench check; once it passes, its line leaves the table in
`qx_cli_untested.c` and its mark leaves this README and the usage.

## Scan folders

`scan` makes one folder per scan, with one preview in it; the page's Add
scan can put more previews in the same folder. Preview N has its own scan
record `previewN.json`, its preview `raw/previewN.dng` and its frames'
files `raw/N_01.dng`, `out/N_01.jpg` and `out/thumbs/N_01.jpg`. Frame
numbers count on through the folder. An older folder's `scan.json` is its
preview 1, with files named `01.dng` and `preview.dng`; `qx` reads and
changes it as it is and renames nothing.

SCAN is a folder's name in `scans/`. Without `--frame`, `render`, `print`
and `dust` go through every preview in the folder; `--frame N` finds the
preview that has frame N, for `look` too. SCAN may also be one preview's
id, `<folder>.previewN` (a preview kept in `scan.json` has the folder's
name as its id), which keeps to that preview. A folder whose name reads
like a preview's id is taken as the folder. A preview whose scan record
cannot be read is said on stderr and does not stop the others; `render`,
`print` and `dust` without `--frame` then exit 1.

With `--json`, `scan` gives the folder's name as `id`. `ls` gives a
`scan` line per preview, `id` the preview's id and `folder` its folder;
the `library` line's `scans` counts folders. A file no scan record names
is in `unknown` on the line of the folder's first readable preview.
`render`, `print`, `look` and `dust` give the preview's id as `id`.

## The Library's commands

The Library's commands run without a scanner and ask the engine what the
page asks it. "Scan record" below is the preview's `previewN.json`, or
`scan.json` in an older folder. `ls` reads each preview as the Library
does (the engine's look and tiles). `render` writes a frame's JPEG and
thumb from its DNG as the Library's Develop button does: the frame's
print from the scan record, the balance measured on its own DNG, a new
name (`out/1_03-2.jpg`) when one is there already, the older one kept in
`earlier`, and the scan record's `out`. A frame with dust removal on is
cleaned on the GPU between its rows and the JPEG, as the Library's
Develop does (see "Dust removal"). `rm` deletes a scan's folder and all
in it, as the page does. It takes a folder only: for a preview's id it
says so and deletes nothing. With `--sancho` or `SANCHO_URL` it first
refuses a folder while a task still scans any of its previews. `print`
takes the scan screen's print rules (`--emulsion` drops the clicks a
film cannot take and sets a frame whose paper it cannot print to no
paper, `--paper P` with `--frame N` is that frame's alone and without it
every frame's, `--paper own` prints on no paper, `--name ""` the
automatic name) and keeps them in the scan record as the scan screen
does, then renders. A click of `--clicks` is a third of 2.5 cc, -297 to
297 each. `--tone` takes the four tone sliders, blacks,
shadows, highlights and whites, -100 to 100 each. `look` shows the
strip's film and the frame's paper, clicks, tone, turn and state for a frame;
`--emulsion`, `--paper`, `--clicks`, `--tone`, `--rotate`,
`--nr on|off` (noise reduction) and `--dust on|off` (dust removal)
change them as the editor does and `--reset` sets clicks, tone, noise
reduction and dust removal back as its Reset does (checked by the
engine, kept in the scan record, not rendered: `render --frame N` does
that); `--compare DIR` writes the editor's look (`current.ppm`, cleaned
of dust when dust removal is on) and its base without clicks, tone or
dust removal (`base.ppm`), turned as shown. `dust` turns dust removal on as
the editor's toggle does and renders each frame whose JPEG was made
without it (frame N always).

`scan` checks `--holder` (`auto` by default), `--emulsion` and `--ppi`
against the engine's lists, claims control, keeps the session alive on
the controller event stream, refuses a busy scanner, names the scan and
writes the scan record as the page does, posts the preview, then streams
it. A reader thread takes the data socket's records, appends each to a
spool file
(`$XDG_CACHE_HOME/qx/spool/<folder>.preview1/<name>@<boot>.<task>.rec`,
else `~/.cache`) and acks it once written; the engine reads the spool
behind it, so a slow engine never makes the scan server wait. The
preview's frames go to stdout (`frame` events with `--json`), what was
detected and the holder into the scan record. The spool is deleted at
the end unless `--keep-spool`. Ctrl-C deletes the task and releases
control.

Without `--preview-only` the preview holds the scanner's place
(`then: wait`) and the scan goes on as the page's does, every rule asked
of the engine: `raw/preview1.dng`, the job (`--frames`, `all` by default,
confirmed; `--fastest` or `--most-dmax`; `--job FILE` for splits, merges
and boxes, in the job text the scan record's `detected` holds), the queue's
tasks posted as the page posts them (a full queue says so and stops
there), then one data socket reads the tasks in turn, each into its own
spool, while the engine writes each frame's DNG and, unless `--no-jpeg`,
its JPEG and thumb. A spool is deleted once its frames are written, kept
(and said) when one failed or with `--keep-spool`. Exit 0 when every
frame asked for was written, else 1. Before each post, an ended task of
the same strip and name is deleted, as the page does to scan it again.

Each window's first image measures Dmax from its calibration, as the
preview's does, and puts the table the engine makes (`PUT
/api/dmax.txt`); a calibration that measures nothing is said, never
fatal. While a window scans, the engine checks its film edge against the
focus map and its band against the probe's peak, and each line it
learns goes to the scanner (`PUT /api/focusmap`). `--probe-focus` posts
a focus probe before each window's frames: `qx` waits for the probe's
crops, measures each, asks the engine for a sweep (more crops), the
focus (`PUT /api/tasks/ID/focus`, kept in the scan record) or to drop the
window, as the page's answer does, and posts the next windows once it
is answered.

Before a scan or a raw window gives control back, the dark calibration
lines it received are added to the dark levels the scan server keeps
(`PUT /api/darklevels`), as the page does, so that a pixel gone faulty is
suggested in the page's Setup. `qx` itself suggests and repairs nothing.

`scan --window x,y,w,h --ppi N --holder H [--bin B]` (bench use, what
`ft crop` was) scans one raw window with no preview, no library and no
frames: x, y, w and h are the API's `window` field, in micrometres on
holder H (x across the film, y along it; H is one of the scan server's
holder ids, not `auto`), at `--ppi` and `--bin` (0 by default: the
scan server picks the bin for the ppi), at the lens table's focus
(offset 0), parking after. `qx` checks only that they are whole
numbers; the scan server checks the window when it is posted and a 422
(an unsafe window) is said and exits 1. The task's records go into a
spool under the strip `window` as any task's do (kept with
`--keep-spool` or when the window failed) and the engine writes the
whole window as `window-<date>-<time>.dng` in the current folder: the
calibrated window with its colour rows realigned (`ftw_dng_begin`
frame 0). A window is not a frame, so it gets no
scan record, JPEG or print.

`develop SPOOL` writes a kept window spool's frames that the scan record
does not have yet, from the preview spool kept beside it, the scan's job and
its print; nothing goes to the scanner. A window whose name changed
since (new Dmax advice changes the plan) is found by its frames.
`--faulty FILE` repairs FILE's CCD pixels too, in the preview and the
frames, for a spool scanned before they were stored in the scan server.

`focusmap get` writes the scanner's focus map to stdout; `focusmap put
FILE` merges FILE's lines into it (a backup put back, or another
scanner's map), as the scanner merges the lines a scan learns.

`faulty put FILE` stores a list of faulty CCD pixels in the scan server,
in place of the one it holds: one a line, the CCD pixel, then its
channels (`2710 g`; none: all three), `#` starts a comment. Pixels are
numbered as in the scanner's own Faul Pixs table: column `c` of a window
at bin 1 that starts at `x` is pixel `x + c + 143`. Every task
from the next one on repairs them in its DNGs and JPEGs. A bad line is
said with its number and the stored list stays. `faulty get` writes the
stored list to stdout.

`stop`, `scan`, `focusmap` and `faulty` hold a session for as long as they run: each claims
control (409: another page or client is in control and scanned, or got
control, less than 30 s ago, exit 3, unless
`--take-over`, which ends that one's job as the page's Take over does),
and releases it at the end, on Ctrl-C and on SIGTERM too; while a stopped task winds down it asks
again (each request keeps the session alive) for up to 10 s.

`log FILE` runs without a scanner or a library and reads a file of any
size. Its lines go to stdout as the engine writes them: `id`, `t`, `topic`,
the line's fields, and `cause` when the line has one. A log whose output
would pass 32 MiB is refused with "this log holds too much to read".

## Microcode and Wi-Fi setup

`microcode status` asks the scan server what the scanner answers as and
which image it keeps, and says it in the engine's words, as the page's
step and Settings do (`--json`: one `microcode` event). `microcode send
FILE` checks FILE with the engine as the page's file picker does
(65536 bytes, its SHA-256 on libft's known list): a file the engine
refuses is never sent, its size and SHA-256 are said, exit 1. A file it
takes is posted while `qx` holds the session (`--take-over` as for
`scan`); the scan server's answer is said in the engine's words, and
when the scanner takes it now, `qx` asks again until the upload ended:
exit 0 once the microcode runs (or is only stored, a scanner already
running one), else 1.

`setup wifi` is for a scan server on its own Wi-Fi (the label's
network), before it is on yours: it speaks plain http to
`http://192.168.4.1` (or `--sancho http://...`; never https, and
`SANCHO_URL` is not used), the setup page's routes only. Without
`--ssid` it lists the networks the scan server sees (name, signal,
security; `network` events with `--json`). `--ssid S` joins S: the
password comes from `--password-file F` (its first line; with it, no
scan first, so a hidden network joins the same way) or is asked on the
terminal without echo; an open network needs none. It is never on the
command line, never printed and wiped from memory once posted. `qx`
waits for the join as the setup page does, says a failure's reason
(exit 1), then finishes the setup and prints the scan server's new
address (`url`), its certificate's SHA-256 (`fingerprint`, none for a
certificate browsers trust) and the page's link with its pairing secret
(`page`), and the command that pins it: `qx --sancho URL --fingerprint
SHA status`. Run again while the scan server's own Wi-Fi is still up
(10 s after setup), it prints the same handoff.

The tests check the file with a `qx` built with a synthetic microcode's
SHA-256 as its only known one (`make test/qx_on_the_synthetic_microcode_list`,
libft's list left out at link time), as `ftwebd_simulated` knows it; the
`qx` you build knows only libft's list.

### On the bench: a Pico over Wi-Fi

`tests/test_cli.py` runs these against `ftwebd_simulated`; on the Pico
(its data ring 96 KiB) they are a hand check (#258), with
`QX_UNTESTED=setup-wifi,microcode-send` until it passes:

1. Flash a Pico with no saved network (or wipe its networks); join this
   machine to the Wi-Fi named on its label.
2. `qx setup wifi`: the list shows your network. `qx setup wifi --ssid
   <yours>` (type the password): it prints `url`, `fingerprint`, `page`.
   A wrong password says `failed: password` and leaves the Pico's Wi-Fi
   up; run it again.
3. Back on your own Wi-Fi: `qx --sancho <url> --fingerprint <fingerprint>
   status` answers the version and keeps the certificate.
4. Scanner powered up in its loader, nothing stored: `qx --sancho <url>
   microcode status` says it waits for its microcode; `qx --sancho <url>
   microcode send <your MICROCOD.3XX>` ends with `the microcode runs`;
   `microcode status` then names it.
5. A whole scan over Wi-Fi: `qx --sancho <url> scan --emulsion
   generic-neg --ppi 3200 --frames 1` writes its frames, no `page fell
   behind`.

`--json` writes one event per line on stdout (`{"event":"queue","id":12,
"data":{...}}`, `{"event":"stop","id":7,"was":"stopping"}`); what `qx` is
doing goes to stderr. Exit codes: 0 done, 1 failed, 2 bad command line, 3
another page or client is in control, 4 the scan server unreachable or its
certificate refused.

## Dust removal

Dust removal runs the page's own WGSL (`quixote/engine/dust/*.wgsl`,
built into `qx`) through wgpu-native, WebGPU's C API, on the graphics
card; the engine's `qx_dust` holds every rule and drives the GPU through
the eight calls of `qx_net_gpu.h`, which `qx_cli_gpu_wgpu.c` answers as
the page's `gpu.js` does. Nothing is computed on the CPU instead: with
no GPU adapter, a CPU one (llvmpipe, lavapipe, SwiftShader) or a `qx`
built without wgpu-native, a frame with dust removal on says why and is
not rendered. On Linux wgpu-native needs a Vulkan driver for the card
(`vulkaninfo --summary`).

wgpu-native is optional and pinned to release v29.0.1.1
(`mk/wgpu.mk`): fetch `wgpu-linux-x86_64-release.zip` (or your
platform's) from
https://github.com/gfx-rs/wgpu-native/releases/tag/v29.0.1.1, unzip it
into a folder of its own and build with `WGPU_NATIVE_DIR=<that folder>`
(it links `lib/libwgpu_native.a`); a `wgpu-native` pkg-config package
of the same version is found without it. The build never downloads it.

The dust network, `dust.bin`, is checked against the SHA-256 the page
was measured with and is never fetched: `qx` takes `$QX_DUST_BIN`, else
`dust.bin` beside `qx` (copy `quixote/www/dust.bin` there when
installing), else `../www/dust.bin` from `qx` in the source tree.

`scan --dust on` turns dust removal on for each frame it scans, as the
scan screen's toggle does: those frames' JPEGs are rendered from their
DNGs, with dust removal, once the frames are written (`develop` does the
same for a frame with dust removal on).

## Preview frame orientation

After a preview, `qx` turns each preview frame right side up as the page
does: the engine's orientation step runs `orient.bin` (the orientation
network, its WGSL in `quixote/engine/orient/*.wgsl`) on the GPU through
wgpu-native and writes the rotation into the frame's print in
the scan record. The network sees the frame turned four ways and their
evidence is averaged (rotation voting); a frame it is unsure about keeps
0 degrees. Like
the page it needs a hardware GPU and the network its SHA-256 pins, and
is silent without them (docs/adr/0001): no GPU, a CPU adapter, a `qx`
built without wgpu-native or no `orient.bin` leave every rotation as it
was. `qx` takes `$QX_ORIENT_BIN`, else `orient.bin` beside `qx`, else
`../www/orient.bin` from `qx` in the source tree.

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
`qx_cli_scan_file` keeps the scan record, `qx_cli_frames` sets up the job,
`qx_cli_tasks` posts the tasks, `qx_cli_engine` asks the engine's rules,
and `qx_cli_library`, `qx_cli_scan` and `qx_cli_develop` do the rest.
`qx_cli_viewer` lists and deletes as the Library does, `qx_cli_recipe`
opens a frame's files and sets its print on an engine, `qx_cli_render`
renders a frame, `qx_cli_print` and `qx_cli_look` change prints,
`qx_cli_window` scans a raw window, `qx_cli_microcode` is the
microcode step and `qx_cli_setup` the Wi-Fi setup, `qx_cli_untested`
the features not yet tested on a scanner, `qx_cli_dust` takes a frame's rows
through dust removal, `qx_cli_dust_frames` is `dust`, and
`qx_cli_gpu_wgpu` (or `qx_cli_gpu_none`) is the GPU. `make test` runs the
readers' tests under whatever `CFLAGS` gives (CI: the sanitizers);
`tests/test_cli.py` runs `qx` against ftwebd_simulated.
