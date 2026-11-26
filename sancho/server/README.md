# ftwebd — the scanner box's web server

> **In transition.** ftwebd now runs the scanner itself (Sancho's task
> queue, in-process: it never starts `ft`) and speaks the JSON task
> routes below, with a session token. The review page described here
> still uses the old routes and does not work against this server until
> it is moved to the new ones.

A landing page and a review screen (spec: the 2026-10-18 landing /
review design). One scan path (2026-11-17 one-scan-path spec): Sancho
drives the scanner and streams records; the page writes every file. The
landing page: a resolution per strip in ppi with the 36x24 frame's MP (Dmax: #N/A, no
estimator yet), the holder, the emulsion, the output (local storage;
network and cloud not yet), recent scans (not yet) and SCAN: a new strip
(`YYYY-MM-DD_a`, the choices kept as `strip.scan`) and its preview.

The review screen: the strip bar fills as the preview scans (the raw
lines from the task's data stream, drawn by the engine: the film as
scanned, flat-fielded with its CAL records' dark and white; Invert, once the
preview is complete, shows the whole strip printed with the selected
frame's balance), then each frame on its own: thumbnails with a state
(pending, confirmed, skipped, queued, scanning, done, retry), the selected one
large as it will print (the preview printed with its clicks and turn;
once scanned, the scan's print), its name (the files' name; empty: the
strip's `<strip>_frameNN`), a crop (drag its edges or the box in the
large view, the strip around it shown), a turn, C/M/Y/D, Confirm and
Skip. Confirmed frames go to the box's batch 3 s after the last decision
(each decision restarts the countdown; Cancel or Esc holds them back):
the first confirm starts a scan, and frames confirmed while it runs
collect into the next job, which runs right after it. Backspace (or
Skip) on a queued frame takes it out of its job (the job re-planned, or
dropped with its last frame); a frame in the job that is scanning cannot
be taken out (Skip is disabled; Stop ends that job). Frames of a job
that failed, was stopped or cleared, or whose window did not hold them,
show "retry": Confirm sends them again, as a job of their own. Beside
the status: "Scanning · N frames left" (nothing when idle; jobs are
never shown), and Clear queue while a job waits (it drops every queued
job on the box). A crop on a frame already queued, scanning or scanned
asks: Rescan (that frame in a job of its own), Keep old crop, Cancel.
Reloading the page (or another tab) rebuilds the batch from the box: its
snapshot plus each job's file; a box restart loses it (the frames show
as not scanned). The page is never locked by a task. Download (JPEG + `.txt`) and All (zip) for the
scanned frames; `1:1` (or the zoom key) shows the print one image pixel
per screen pixel.

Keys, as presets matched on the typed character (`?` or `/` shows them
and picks the preset; kept per browser):

| | qwerty | dvorak |
|---|---|---|
| D + / − | Q / A | ' / A |
| C + / − | W / S | , / O |
| M + / − | E / D | . / E |
| Y + / − | R / F | P / U |
| turn left / right | T / G | Y / I |
| name, zoom | N, Z | B, F |

Every preset: ← → frames, Home End, Enter confirm, X skip, Backspace back
to pending, 0 reset C/M/Y/D, Esc.

A window keeps one pixel count (the strip's ppi on a 36 mm long side):
a cropped frame needs more ppi for it, and its run scans at that; the
page says so under the job list. Partial and half frames would raise it
for their whole run: they show "under construction" (skipped, Confirm
refused) until per-frame resolution.

The box does no image or planning work. The page does, in C compiled to
wasm (`quixote/engine`, `ftweb.wasm` in a worker): it plans the share
windows, cuts each window scan as it lands, measures each frame's colour
balance and prints (one frame a call; `ftdev` runs the same engine on
files). ftwebd owns the scanner: it runs the page's
tasks (one scan window each) through Sancho's queue in its own process,
streams what happens, keeps the strip's files (checking `strip.job` and
`strip.print` with libft before it writes them) and the ledger of past
scans (`ledger.txt`).

## Debian

The Linux scanner box (Debian 13, Adaptec 2940AU; the scanner is
`/dev/sg1`). ft talks SG_IO there (`ft/README.md`: Linux).

```
apt install build-essential pkg-config git libjpeg-dev liblcms2-dev \
    libmbedtls-dev                 # TLS for https targets (trixie: 3.6)
git clone <this repo> /root/flexcolor && cd /root/flexcolor
make -C sancho/server            # ./ftwebd (SG_IO)
# ftweb.wasm needs the wasi-sdk, which the box lacks: on a PC
#   make -C quixote/engine www
#   scp quixote/www/ftweb.wasm root@<box>:/root/flexcolor/quixote/www/
mkdir -p /root/run && cd /root/run
ln -s /root/flexcolor/sancho/server/ftwebd .
ln -s /root/flexcolor/quixote/www www
cp <MICROCOD.3XX> .              # vendor file, never in the repo
setsid nohup ./ftwebd --microcode /root/run/MICROCOD.3XX \
    > /root/run/ftwebd.log 2>&1 < /dev/null &
```

Then open `https://<box>:8080/` (ftwebd listens on every interface;
HTTPS below).
Run as root: the scanner's sg node is root-only (`/dev/sg1` root:root
0600). Strips go to `/root/run/strips/`; `focus.txt` (the lens model,
read once at start) is optional (without it the built-in curve, and
`/api/focus.txt` answers 404). After a power-up ftwebd uploads the
scanner's microcode by itself (at start, or before the next scan when
the scanner comes back later): the image the page handed over (stored
in `--state-dir`, default `/var/lib/ftwebd`, as `MICROCOD.3XX`), else
`MICROCOD.3XX` from `--microcode`, else beside ftwebd, else the current
directory.
Stop: `pkill -x ftwebd` (SIGTERM: the running scan is aborted, the
scanner parked), then the `setsid` line again. Don't rebuild during a
scan: the link means the next start runs the new binary.

### HTTPS

The page needs a secure context (OPFS for the data stream, the File
System Access API for the share folder), and plain http on a LAN IP is
not one, so ftwebd serves https on `--port` (8080): open
`https://192.168.1.145:8080/`. A plain `http://` request on that port
gets a 301 to the same URL as https. The certificate is self-signed:
each browser warns once per device (Advanced, then proceed), and warns
again after the certificate is remade. Vendor-domain certificates come
before release.

At start ftwebd makes `sancho.key` (ECDSA P-256, 0600) and
`sancho.crt` (CN Sancho, 10 years; subjectAltName: every non-loopback
IPv4 address of the machine, 127.0.0.1, localhost, the host name and
`<host>.local`) in `--tls-dir` (default: the working directory, beside
`strips/`) when they are missing or not a pair, and remakes them when
one of the machine's current addresses is not in the certificate (a new
DHCP lease: restart ftwebd). `--no-tls` serves plain http as before
(and needs no key). `ftwebd_fake` is plain unless given `--tls` (the
tests speak `http://127.0.0.1`).

`ftwebd.service` runs the same from systemd (`systemd-analyze verify`
accepts it; not yet enabled on the box):
`cp sancho/server/ftwebd.service /etc/systemd/system/ && systemctl
daemon-reload && systemctl enable --now ftwebd` (stop the `setsid` one
first: both want port 8080).

Strips live in `strips/<name>/`. Sancho keeps no scan data there (and
no image in memory past the page's ack): a preview or share
task's lines go to the page through its data stream (below), and the
page saves them. The strip folder holds only small state files:
`strip.preview.job`, `strip.job`, `strip.scan`
(the landing page's choices), `strip.review` (each frame's decision),
`strip.print` (emulsion, names, clicks and turns) and `strip.focus` (the
page's measured focus for the strip).
Every file ftwebd writes goes to `<file>.tmp` and is renamed over it: a
GET racing a write gets the old file or the new one, whole.

## Data stream

Each preview and share task streams its scan data to the page
from a fixed ring in RAM (`sancho/sc_data.h`, `SC_DATA_RING_BYTES` =
256 KiB, no heap: 5 of the widest bin-1 lines, 32 mm at 6300 ppi =
47622 B, or 11 of the widest bin-2 lines, 23814 B). When the ring is
full the scan waits for the page's ack: Sancho stops reading and the
scanner pauses. One task owns the ring at a time: the next task's scan
waits until the page has acked the last task's records (an ERROR
record's task excepted). The controller gone (no page for 30 s, the
watchdog's bound) lets the ring go; a page back within it resumes.

The data socket, `GET /api/data` upgraded to a WebSocket
(`sancho/server/data_socket.h`), carries the records: one binary
message per record, as below. The page says `hello <token>` first (no
token 4401, another's 4403), then `open <task> <from>` (the records
from index `from` on; those below are freed: the page has them) and
`ack <task> <n>` once the records below `n` are written (`4294967295`:
all). One data socket at a time: a newer one's hello takes over (4000
to the older). 4404 no such task, 4410 the task
ended and the ring holds none of its records from `from` on. After the
task's last record the socket stays open; the page closes it. Sancho
pings every 15 s; nothing heard for 30 s, the socket ends. Received
frames and sent records keep the controller alive; an idle socket does
not (the event stream does).

A record, little-endian:

```
[u8 type][u32 index][u32 length][length bytes]
```

`index` counts every record of the task from 0, one number over all its
scans (crop 0 the window or preview, 1..8 the focus crops in order), so
a reconnect at `from=N` loses nothing and repeats nothing. Each scan:

| type | | index | bytes |
|---|---|---|---|
| 1 | HEADER | i | text `key=value\n`: `crop`, `preset` (preview\|crop), `ppi`, `px` (pixels per line), `x`, `lines` (image lines expected), `y`, `bin`, `blklen` (bytes per line, px x 6), `cal_lines` (250), `ccd`, `optic`, `lamp`, `image_base` |
| 3 | FAUL | i + 1 | the Faul Pixs table as the scanner sent it (the old `.raw.faul`); empty when its read failed |
| 2 | CAL | i + 2 .. i + 251 | one calibration line each (200 dark, then 50 white; the old `.raw.cal`) |
| 4 | IMAGE | image_base = i + 252 on | one image line each (the old `.raw`); its line number is index − image_base |
| 5 | END | after the last line | text `crop=K kept=N wanted=M`: the scan is whole |
| 6 | ERROR | the next | text, the reason: a scan failed or the task was stopped; every record not acked was dropped, the task leaves no data (the page deletes what it saved) |

A focus sweep's crops come one scan after the other; a waiting task's
stream stays open until its answer's scans come. No `progress file`
line is sent for these tasks.

## Preview

The page shows each frame as soon as the preview has passed the gap after
it: the worker calibrates the raw lines the data stream brings
(its CAL records come before them) and feeds them to the streaming
detector (`libft/science/ft_stream_detect`); a sealed frame prints with its own
balance and can be named, turned, nudged, cropped, confirmed or skipped
at once; it stays as shown (later lines only add frames). Frames
confirmed while the preview runs go to the batch once it has ended.

## Tasks

A task is one scan window: `preview` (the whole holder, the standard
525 ppi preview), `share` (a window in micrometres at a ppi
and bin, at a focus offset, or after a focus sweep the page scores and
answers). The queue holds 32; they run one after the other on one
executor thread; a failed task is marked so and the next runs; a task
is checked against the optics' limits when it is added, before anything
moves. `then: "wait"` holds the position 30 s for the next task, `home`
parks at once.

One page controls the scanner at a time (`POST /api/session` gives its
token); other devices are viewers: the queue, the progress lines and the
ledger, no image data. A controller with no open event stream and no
request for 30 s is gone; during a job that ends the job: the running
task is aborted (its data dropped: an ERROR record), the queue cleared, the scanner
parked and a `job` line written to the ledger. Another device may take over (`?force=1`): the same
happens first.

## The page's files

`index.html` (< 14 KB: the shell renders from the first packet),
`review.js` (the review screen, deferred), `ftweb.js` (the worker) and
`ftweb.wasm` (~210 KB, ~90 KB gzip). They are sent with an ETag and
`no-cache`: the browser keeps them and asks only whether they changed.

## Not yet

Per-frame resolution; contrast, sharpening and NR per frame; recent scans; a vim
keymap; pushing JPEGs to the phone (Web Share) or a
NAS.

## API

LAN; JSON answers (errors: `{"error": "..."}`) unless said. A request
carries the controller's token as the header `X-Sancho-Token` or the
query's `token=` (an EventSource cannot send headers); routes marked
*viewer* answer without one, the rest say 401 (no token) or 403 (another
token). `POST /api/strips` takes a form body
(`application/x-www-form-urlencoded`), the task routes JSON.

| | |
|---|---|
| `GET /`, `/index.html`, `/<file>` | *viewer*; the page's files (from `--www`; ETag, 304 while unchanged) |
| `GET /setup/microcode` | *viewer*; `{"scanner":"loader\|microcode\|none","stored":null\|{"sha256","version","models"},"state":"idle\|uploading\|failed","error":null\|".."}` (scanner: what answered at the last open; state: the last upload of an image) |
| `POST /setup/microcode` | the MICROCOD.3XX's bytes (`application/octet-stream`): 400 `{"error":"size","size":N}` unless 65536 bytes; 422 `{"error":"unknown","sha256":".."}` unless on libft's known list (`libft/core/ft_microcode.c`); 409 during a job or an upload; else stored in `--state-dir` (tmp, fsync, rename) and 202 `{"stored":{..},"uploading":bool}`: a scanner not running its microcode gets it on a thread of its own (poll `GET` until `scanner` is `microcode`); a running one is sent nothing |
| `GET /api/status` | *viewer*; `{"version"}` |
| `GET /api/scans` | *viewer*; recent scans: `[]` (to come) |
| `POST /api/session[?force=1]` | *viewer*; claim: 200 `{token, epoch}`; 409 `held` (idle, its controller alive) or `busy` (a job, its controller alive); a controller gone 30 s: its job ended, then granted; `force=1`: the job ended, then granted |
| `DELETE /api/session` | release; 409 `busy` during a job |
| `GET /api/tasks` | *viewer*; `{rev, is_park_failed, is_ledger_failed, tasks: [{id, strip, kind, name, frames, state, reason, crops}]}`, state `queued\|running\|waiting\|done\|failed\|stopped` |
| `POST /api/tasks` | a task, e.g. `{"strip":"a","kind":"share","name":"w03","window":{"x":1200,"y":38500,"w":24600,"h":37000,"ppi":3200,"bin":1},"focus":{"offset":-1180},"frames":[3,4],"then":"wait"}` (a sweep: `"focus":{"sweep":[-500,0,500],"crop":{"x":..,"y":..,"w":..,"h":..}}`; a preview: no window, no focus): 202 `{id}`; 422 a bad body or an unsafe window or offset; 404 no such strip; 409 the name exists; 507 the queue is full |
| `PUT /api/tasks/{id}/focus` | a waiting task's answer, `{"offset":N}` (the window follows) or `{"sweep":[..]}` (more crops, 8 in all): 200; 404; 409 not waiting; 422 |
| `GET /api/data` | *viewer* at the HTTP level (its `hello` carries the token); the data socket, a WebSocket (Data stream, above); 400 without `Upgrade`; 503 while two are not yet greeted |
| `DELETE /api/tasks/{id}` | 200 `{"ok":true,"was":"dropped"}` (queued or ended) or `"stopping"` (running or waiting: aborted, parked); 404 |
| `DELETE /api/tasks?state=queued` | 200 `{"dropped":n}` |
| `GET /api/tasks/events?since=rev` | *viewer*; SSE, `id:` the event's number: `event: queue` (the snapshot, as `GET /api/tasks`), `event: session` (`{rev, has_controller, epoch}`), `event: line` (`{id, text}`: a task's progress in the `progress ...` grammar (libft/core/ft_progress.h: `progress calibration k/n` for the calibration floods, then `progress lines k/n` for the image's), and its scanner's words); without `since` or `Last-Event-ID`: the latest queue and session events first; a `: keepalive` comment while nothing happens; one controller stream (a newer one takes over, the older ends) and two viewers' (a third: 503) at a time |
| `GET\|PUT /api/focus.txt` | the lens model; PUT checked with libft (422), used from the next start; GET 404: none (the built-in curve) |
| `GET\|PUT /api/dmax.txt` | the Dmax the page measured from the calibration lines (one row per optical scale, `libft/science/ft_dmax_text.h`); PUT checked with libft (422); GET 404: none measured yet (the page shows #N/A) |
| `GET /api/ledger` | *viewer*; the ledger, text: one `task id=..` line per ended task, one `job strip=..` line per ended job, one `file task=.. strip=.. frame=.. file=.. result=written\|failed bytes=.. [reason=".."]` line per file the page reported (the last 256) |
| `PUT /api/ledger/{id}` | `{"stats":"..."}` on task id's line, once: 200; 202 held until the task's line is written; 404; 409 already; 422 |
| `GET\|PUT /api/focusmap` | the focus map, text (`focusmap.h`); PUT merges lines, all or none: 200 `{"ok":true,"changed":n}`; 400 a bad line; 507 full. Kept in RAM, written whole to `focusmap.txt` at a job's end and on a clean stop |
| `GET /api/focusmap/status` | `{"state":"missing\|loaded\|corrupt","cells","dirty","store_failed"}` (state: how the map started) |
| `POST /api/ledger/files` | a file the page wrote or failed to write: `{"task":7,"strip":"a","frame":3,"file":"a/03.dng","result":"written"\|"failed","bytes":N[,"reason":".."]}`, a `file` line with Sancho's time: 200; 404 no such strip; 422 a bad body, or a value with a space |
| `GET /api/strips` | *viewer*; `[{name, job, png, print}]` |
| `POST /api/strips` `name=[&ppi=&holder=&emulsion=[&jpeg=1\|0]]` | the folder created; with the landing page's choices, kept as `strip.scan` (+ `created =`, and `jpeg = yes\|no` when given: the strip's JPEG box); 422 on a bad name or choice |
| `GET\|PUT /api/strips/{s}/strip.job`, `strip.print`, `strip.preview.job`, `strip.review`, `strip.focus`, `strip.undo` | the whole file; PUT checked (422); `strip.review` lines are `<frame> pending\|confirmed\|skipped[ ppi=N][ peek=0\|1]` (a frame's own resolution and focus peek); `strip.undo`'s job texts must parse |
| `GET /api/strips/{s}/strip.scan` | the landing page's choices (read only) |

## Linux

`make` builds `ftwebd` (SG_IO); `make ftwebd_fake` the same on ftio's
scripted fake scanner (`ftio/test/ftio_fake.c`), which
`tests/test_ftwebd.py` drives; `make test` runs the JSON reader's own
tests. A local run without a scanner:

```
make -C quixote/engine www && make -C sancho/server ftwebd_fake
mkdir -p /tmp/run && cd /tmp/run
FTIO_FAKE_DEVS=micro-scan <repo>/sancho/server/ftwebd_fake --www <repo>/quixote/www
```

`http://127.0.0.1:8080/` then (the fake is plain; `--tls` for https).
