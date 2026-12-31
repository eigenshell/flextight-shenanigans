# ftwebd — the scanner box's web server

## Install

A Linux PC with a SCSI card Linux supports (an Adaptec 2940AU here) and
the scanner on its bus. On Debian 13:

1. Build the scan server and the page's engine:

       apt install build-essential pkg-config git curl libjpeg-dev liblcms2-dev libmbedtls-dev
       git clone <this repo> /root/flexcolor && cd /root/flexcolor
       make -C sancho/posix                                         # sancho/posix/ftwebd
       eval "$(tools/site/deps.sh)" && make -C quixote/engine www   # quixote/www/ftweb.wasm

   (Or build `ftweb.wasm` on another PC and copy it into
   `/root/flexcolor/quixote/www/`.)

2. Give it a folder and start it as root (the scanner's `/dev/sgN` is
   root's):

       mkdir -p /root/run && cd /root/run
       ln -s /root/flexcolor/sancho/posix/ftwebd . && ln -s /root/flexcolor/quixote/www www
       ./ftwebd

3. Open `https://<the PC>:8080/` from any device on the network. The
   browser warns once about the self-signed certificate (HTTPS below).
   The first time, the page asks for the scanner's microcode,
   `MICROCOD.3XX` (any FlexColor from 3.6.6 to 4.8.13 has it); the scan server
   keeps a copy in `/var/lib/ftwebd`. Ctrl+C stops it: a running scan
   is aborted and the scanner parked.

4. To start it with the PC instead:

       cp /root/flexcolor/sancho/posix/ftwebd.service /etc/systemd/system/
       systemctl daemon-reload && systemctl enable --now ftwebd

Debian, below, is the scanner box as it runs now.

> **In transition.** ftwebd now runs the scanner itself (the scan server's
> task queue, in-process: it never starts `ft`) and speaks the JSON task
> routes below, with a session token. The review page described here
> still uses the old routes and does not work against this server until
> it is moved to the new ones.

A landing page and a review screen (spec: the 2026-10-18 landing /
review design). One scan path (2026-11-17 one-scan-path spec): the scan
server drives the scanner and streams records; the page writes every file. The
landing page: the holder, the emulsion, the output (local storage;
network and cloud not yet), recent scans and SCAN: a new scan in the
page's library (`scans/<YYYY-MM-DD_NNN>/preview1.json`, the choices) and its
preview. Add scan, in the header while a scan is open in the review, puts the
next preview (`preview2.json`) in that scan's folder.
The landing page asks for no resolution: that is picked per frame, once the
preview has named the holder, from what that holder can scan. `ppi` in
`previewN.json` is what a frame without its own starts on.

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
Skip. Confirmed frames go into a job 3 s after the last decision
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
job on the box). SCAN and Add scan leave the preview for a new scan or a new
preview in the same folder: confirmed frames that were never scanned, stopped
and cleared ones too, go back to undecided, in the open scan, the latest
preview of the folder last opened and every scan the scan server's task list
names. When no frame of the preview being left was scanned, it is empty: once
the scan server has taken the new preview, the empty one is deleted, and its
folder too when only its log is left. Add scan then gives the new preview the
same number and frame numbers. Add scan is refused while the latest preview, or
frames scanned for it, are not saved to the folder yet ("preview N is not saved
yet: open the scan first"), and for a folder name the scan server cannot use.
Opening a scan whose preview is not the scan server's newest undecides its
unscanned confirmed frames too, as another film may be in the holder; a reload
in the middle of a scan goes on. While the task list cannot be read, nothing is
undecided and nothing starts by itself. A crop on a frame already queued,
scanning or scanned asks: Rescan (that frame in a job of its own), Keep old
crop, Cancel. Reloading the page (or another tab) rebuilds the job from the
box: its snapshot plus each job's file; a box restart loses it (the frames show
as not scanned). The page is never locked by a task. Download (JPEG + `.txt`)
and All (zip) for the scanned frames; `1:1` (or the zoom key) shows the print
one image pixel per screen pixel.

A folder holds 99 frames: a frame past 99 is shown but cannot be confirmed
("press New scan"), and Add scan is refused once the next preview would start
past 99.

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

Each frame scans at its own ppi, whatever its crop (one under 1500 scans
at up to 1500, the least the optics focus at); frames of one ppi that lie
side by side can share a window.

The box does no image or planning work. The page does, in C compiled to
wasm (`quixote/engine`, `ftweb.wasm` in a worker): it plans the
scans, cuts each window scan as it lands, measures each frame's colour
balance and prints (one frame a call; `ftdev` runs the same engine on
files). ftwebd owns the scanner: it runs the page's
tasks (one scan window each) through the scan server's queue in its own process,
streams what happens and keeps the last 4 ended tasks in RAM (the
ledger). The scan server stores no user data: the page writes every scan into
its library.

## Debian

The Linux scanner box (Debian 13, Adaptec 2940AU; the scanner is
`/dev/sg1`). ftwebd talks SG_IO there (`io_scsi_posix.c`).

```
apt install build-essential pkg-config git libjpeg-dev liblcms2-dev \
    libmbedtls-dev                 # TLS for https targets (trixie: 3.6)
git clone <this repo> /root/flexcolor && cd /root/flexcolor
make -C sancho/posix            # ./ftwebd (SG_IO)
# ftweb.wasm needs the wasi-sdk, which the box lacks: on a PC
#   make -C quixote/engine www
#   scp quixote/www/ftweb.wasm root@<box>:/root/flexcolor/quixote/www/
mkdir -p /root/run && cd /root/run
ln -s /root/flexcolor/sancho/posix/ftwebd .
# an older box re-points its link once, to the new path:
#   ln -sf /root/flexcolor/sancho/posix/ftwebd /root/run/ftwebd
ln -s /root/flexcolor/quixote/www www
cp <MICROCOD.3XX> .              # vendor file, never in the repo
setsid nohup ./ftwebd --microcode /root/run/MICROCOD.3XX \
    > /root/run/ftwebd.log 2>&1 < /dev/null &
```

Then open `https://<box>:8080/` (ftwebd listens on every interface;
HTTPS below).
Run as root: the scanner's sg node is root-only (`/dev/sg1` root:root
0600). `focus.txt` (the lens model,
read at start and after each PUT) is optional (without it the built-in
curve, and `/api/focus.txt` answers 404). After a power-up ftwebd uploads the
scanner's microcode by itself (at start, or before the next scan when
the scanner comes back later): the stored image, kept in
`microcode.flash` in `--state-dir` (default `/var/lib/ftwebd`) as the
Pico keeps it in flash. The page hands it over; while none is stored,
ftwebd imports `MICROCOD.3XX` from `--state-dir` at start, else the
`--microcode` file. Only an image on libft's known list is stored.
Stop: `pkill -x ftwebd` (SIGTERM: the running scan is aborted, the
scanner parked), then the `setsid` line again. Don't rebuild during a
scan: the link means the next start runs the new binary.

### HTTPS

The page needs a secure context (OPFS for the data stream, the File
System Access API for the library folder), and plain http on a LAN IP is
not one, so ftwebd serves https on `--port` (8080): open
`https://<box address>:8080/`. A plain `http://` request on that port
gets a 302 to the same URL as https. The certificate is self-signed:
each browser warns once per device (Advanced, then proceed), and warns
again after the certificate is remade. Vendor-domain certificates come
before release.

ftwebd keeps its key and certificate in one record, `sancho.tls` (0600)
in `--tls-dir` (default: the working directory), as the Pico keeps them
in flash: an ECDSA P-256 key and a certificate (CN Scanner, 820 days
from the day it is made; subjectAltName: 127.0.0.1, every up
non-loopback IPv4 address of the machine, localhost, the host name and
`<host>.local`). Every second it looks at the addresses and remakes the
certificate, with the same key, when one is not in it (a new DHCP
lease); handshakes in flight are dropped, open connections carry on. A
remake that fails is tried again later and later, up to once a minute. It
is also remade within 30 days of its end. Without `sancho.tls`, an
older `sancho.key` and `sancho.crt` in `--tls-dir` are taken over when
they are a pair naming every current address, so a browser that
trusted them does not warn again; they are left in place. TLS 1.2 only
(ChaCha20-Poly1305 first, then AES-128-GCM) with session tickets, as on
the Pico. `--no-tls` serves plain http as before (and needs no key).
`ftwebd_simulated` is plain unless given `--tls` (the tests speak
`http://127.0.0.1`).

The build needs mbedTLS 3.6: the system's when it is 3.6 or a later 3.x
(Debian trixie), else a 3.6 source tree built into `mk/build/`:
`make -C sancho/posix MBEDTLS_36_DIR=$PICO_SDK_PATH/lib/mbedtls`.

`ftwebd.service` runs it from systemd without `--microcode`, as the
Pico runs: the stored image, else `MICROCOD.3XX` in `--state-dir`, else
the page's setup step (`systemd-analyze verify` accepts it; not yet
enabled on the box):
`cp sancho/posix/ftwebd.service /etc/systemd/system/ && systemctl
daemon-reload && systemctl enable --now ftwebd` (stop the `setsid` one
first: both want port 8080).

The scan server keeps no scan data (and no image in memory past the page's
ack): a preview or scan task's lines go to the page through its data
stream (below), and the page writes them into its library. A task's
`strip` is the page's scan id, a label only. Its own files are the
scanner's: `focus.txt`, `dmax.txt`, `faulty.txt`, `focusmap.txt` and
`darklevels.dat`. Every file
ftwebd writes goes to `<file>.tmp` and is renamed over it: a GET racing
a write gets the old file or the new one, whole.

## Data stream

Each preview and scan task streams its scan data to the page
from a fixed ring in RAM (`sancho/core/sc_data.h`, `SC_DATA_RING_BYTES`:
128 KiB on Linux, 96 KiB on the Pico, no heap: 2 of the widest bin-1
lines, 32 mm at 6300 ppi = 47622 B, or 5 (the Pico: 4) of the widest
bin-2 lines, 23814 B). When the ring is full the scan waits for the
page's ack: the scan server stops reading and the scanner pauses. A wait over
1 s (2 s during calibration) fails the scan, on both platforms: its
remaining lines are dropped while the scanner finishes its pass, the
stream ends with an ERROR record and the task ends `failed`, reason
`page fell behind`. One task owns the ring at a time: the next task's
scan waits until the page has acked the last task's records (an ERROR
record's task excepted). The controller gone (no page for 30 s, the
watchdog's bound) lets those records go; a page back within it still
reads them.

The data socket, `GET /api/data` upgraded to a WebSocket
(`sancho/api/sc_api.h`, the data socket: `libsancho.a`'s, the Pico's too),
carries the records: one binary
message per record, as below. The page says `hello <token>` first (no
token 4401, another's 4403), then `open <task> <from>` (the records
from index `from` on; those below are freed: the page has them) and
`ack <task> <n>` once the records below `n` are written (`4294967295`:
all). One data socket at a time: a newer one's hello takes over (4000
to the older, at once). 4404 no such task, 4410 the task
ended and the ring holds none of its records from `from` on. After the
task's last record the socket stays open; the page closes it. The scan
server pings every 15 s; nothing heard for 30 s, the socket ends. Received
frames and sent records keep the controller alive; an idle socket does
not (the event stream does). Alive is not in use: see the claim, below.

A record, little-endian:

```
[u8 type][u32 index][u32 length][length bytes]
```

`index` counts every record of the task from 0, one number over all its
scans (crop 0 the window or preview, 1..12 the focus crops in order), so
a reconnect at `from=N` loses nothing and repeats nothing. Each scan:

| type | | index | bytes |
|---|---|---|---|
| 1 | HEADER | i | text `key=value\n`: `crop`, `preset` (preview\|crop), `ppi`, `px` (pixels per line), `x`, `lines` (image lines expected), `y`, `bin`, `line_period` (the timer byte of one line's time, 2 is the shortest), `blklen` (bytes per line, px x 6), `cal_lines` (250, or 0: the lines came with an earlier scan), `cal_from=1` (with this task's first scan) or `cal_task` (in a single pass: with the first scan of the task with this id), `ccd`, `optic`, `lamp`, `image_base` |
| 3 | FAUL | i + 1 | the Faul Pixs table as the scanner sent it (the old `.raw.faul`), the pixels of `faulty.txt` the scanner does not list added to their channels as `<CCD pixel>\t+999\tadded` (without `added`: the scanner lists it itself). When its read failed: a table of `faulty.txt`'s pixels alone, empty without any. A channel holds 64; how many did not fit is logged |
| 2 | CAL | i + 2 .. i + 251 | one calibration line each (200 dark, then 50 white; the old `.raw.cal`); none when the header says `cal_lines=0` |
| 4 | IMAGE | image_base = i + 252 on | one image line each (the old `.raw`); its line number is index − image_base |
| 5 | END | after the last line | text `crop=K kept=N wanted=M`: the scan is whole; a preview that read the holder's barcode adds ` holder_code=770C` (4 hex digits), ` holder_code=none` (no code read) or ` holder_code=unclear` (lines disagreed), then ` holder=24x217`, the holder id the preview ran on: the page decides the holder (libft `ft_decide_holder`) |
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
confirmed while the preview runs go into a job once it has ended.

## Tasks

A task is one scan window: `preview` (the whole holder, the standard
525 ppi preview), `scan` (a window in micrometres at a ppi
and bin, at a focus offset, or after a focus sweep the page scores and
answers). The queue holds 32; they run one after the other on one
executor thread; a failed task is marked so and the next runs; a task
is checked against the optics' limits when it is added, before anything
moves. `then: "wait"` holds the position 30 s for the next task, `home`
parks at once.

A scan with `"single_pass":true` (experimental) keeps its window open for
the next one: a following `single_pass` task with the same strip, holder,
ppi, bin, sideways position, width and exposure is scanned in it, without
parking and without calibrating again. It gets no calibration lines of its
own, so it must say which ones its page has: `"calibration":7` means those of
every task from id 7 on. Any other task closes the window first and runs
as ever; so do a delete, a failure and the end of the 30 s.

One page controls the scanner at a time (`POST /api/session` gives its
token); other devices are viewers: the queue, the progress lines and the
ledger, no image data. Control stays until another client asks for it.
A plain claim is refused while a task is queued, waiting or running,
while a finished task's records are not all acked (11 min after the last
one read at most), while the controller has said it has unfinished work
(`PUT /api/session?unfinished=1`: a page counting down to a scan, or
still saving a frame), and for 30 s after the last of these or after
the controller got control. After that it is granted, open event stream
or not. A controller with no open event stream and no
request for 30 s is gone; during a job that ends the job: the running
task is aborted (its data dropped: an ERROR record), the queue cleared and the
scanner parked; the ledger keeps the task that was running. Another device may take
over (`?force=1`): the same happens first.

The ledger: the last 4 tasks that ended (and ran), 16 bytes each in RAM,
no file: run (boot id), task id, scan (its label's FNV-1a hash), kind,
first frame, result, reason and whether the window was scanned whole.
Task ids start at 1 each run; the page keys its spools and written
frames by (boot, id). A page that comes back (a reload, a take-over)
reads it to see what ended while it was away and queues the frames not
written again.

## The page's files

`index.html` (< 14 KB: the shell renders from the first packet),
`review.js` and its parts `review_*.js` (the review screen, deferred;
`review.js` lists the parts), `ftweb.js` (the worker) and
`ftweb.wasm` (~210 KB, ~90 KB gzip). They are sent with an ETag and
`no-cache`: the browser keeps them and asks only whether they changed.

## Not yet

Contrast, sharpening and NR per frame; a vim
keymap; pushing JPEGs to the phone (Web Share) or a
NAS.

## API

LAN; JSON answers (errors: `{"error": "..."}`) unless said. A request
carries the controller's token as the header `X-Scanner-Token` or the
query's `token=` (an EventSource cannot send headers); routes marked
*viewer* answer without one, the rest say 401 (no token) or 403 (another
token). Bodies are JSON or text, at most 16 KiB (413), the microcode's
64 KiB, and never chunked (400). HTTP/1.1 connections are kept (one TLS
handshake for many requests) until the peer closes, sends `Connection:
close`, or idles 30 s; the event stream and the data socket keep theirs
to themselves. `GET /api/tasks` and `GET /api/focusmap` come chunked
(rendered a task or a record at a time, never copied whole); the rest carry a
`Content-Length`. The routes are `libsancho.a`'s (`sancho/api/sc_api.c`, the
Pico's too); the app adds the microcode's and the setup portal's
(`sancho/app/sc_portal.c`: here it says the system manages the network;
ftwebd_simulated gives it a scripted radio, `test/scripted_wifi.c`). ftwebd
serves every connection from one poll
loop in `ftwebd.c` over the app's connection table
(`sancho/app/sc_server.c`, the Pico's too: 64 slots and 64 waiting here,
the first byte deciding TLS or plain, 10 s for it and the handshake, an
idle kept connection given up for a waiting one, and one that sent
nothing 2 s after its handshake for a waiting one that has; nothing
waits on one page; TLS stepped without waiting); `net_posix.c` is its
sockets. Each connection's HTTP is `libsancho.a`'s state machine
(`sancho/api/sc_conn.c`); its other threads are the executor's (which
also runs the microcode's upload after a POST) and the stop signal's.
TLS runs on the loop only.

| | |
|---|---|
| `GET /`, `/index.html`, `/<file>` | *viewer*; the page's files (from `--www`; ETag, 304 while unchanged) |
| `GET /setup/microcode` | *viewer*; `{"scanner":"loader\|microcode\|none","stored":null\|{"sha256","version","models"},"state":"idle\|uploading\|failed","error":null\|".."}` (scanner: what answered at the last open; state: the last upload of an image) |
| `POST /setup/microcode` | the MICROCOD.3XX's bytes (`application/octet-stream`): 400 `{"error":"size","size":N}` unless 65536 bytes; 422 `{"error":"unknown","sha256":".."}` unless on libft's known list (`libft/core/ft_microcode.c`); 409 during a job or an upload; else stored in `--state-dir`'s `microcode.flash` (two copies) and 202 `{"stored":{..},"uploading":bool}`: a scanner not running its microcode gets it as the executor's next job (all SCSI is the executor's; poll `GET` until `scanner` is `microcode`); a running one is sent nothing |
| `POST /setup/microcode/send` | the controller, no body: restarts a scanner running its microcode into its loader and uploads the stored image, as the executor's next job: 202 `{"uploading":true}`, then poll `GET`. 409 during a job or an upload, with none stored, or unless `scanner` is `microcode`. `failed` with `scanner` `microcode`: nothing was uploaded, the old one still runs; with `none`: switch the scanner off and on. Not tried on a real scanner yet |
| `GET /api/status` | *viewer*; `{"version"}`, plus `"scanner_id"` once the scanner's ID is read from its flash (a scan's page reads, or the loader's page before the microcode's upload; forgotten when an open finds the loader or no scanner) |
| `POST /api/session[?force=1]` | *viewer*; claim: 200 `{token, epoch}`; 409 `busy` (a job, its controller alive) or `held` (its controller alive, with unfinished work or less than 30 s after its last work); a controller gone 30 s: its job ended, then granted; `force=1`: the job ended, then granted |
| `PUT /api/session?unfinished=1` | the controller has work the queue does not show; `unfinished=0`: done. Forgotten at every claim |
| `DELETE /api/session` | release; 409 `busy` during a job |
| `GET /api/tasks` | *viewer*; `{rev, boot, is_park_failed, tasks: [{id, strip, kind, name, frames, state, reason, crops}]}`, state `queued\|running\|waiting\|done\|failed\|stopped` |
| `POST /api/tasks` | a task, e.g. `{"strip":"a","kind":"scan","name":"w03","window":{"x":1200,"y":38500,"w":24600,"h":37000,"ppi":3200,"bin":1},"focus":{"offset":-1180},"frames":[3,4],"then":"wait","holder":"24x217"}` (`holder` is a holder id from `GET /api/holders`; a preview may say `"auto"`: a first pass reads the holder code off the lead (658 lines at 525 ppi), and a code that is missing, unclear or paired with no holder ends the task `unrecognized holder`, the holder parked; the holder's definition sets the preview's ppi and length and ends every pass, a window past its end is a 422, and a definition that fails its rules ends the task `invalid holder definition` before the scanner moves (on `"auto"`, after the barcode pass, the holder parked); a sweep: `"focus":{"sweep":[-500,0,500],"crop":{"x":..,"y":..,"w":..,"h":..}}`; a preview: no window, no focus; `"exposure":200` asks a scan for 2x the light per line at 2x the time, 100..225, by a longer line period with the drum slowed to match; `"single_pass":true` and `"calibration":<id>`: see Tasks): 202 `{id}` (ids start at 1 each run); `strip` is the page's scan id, a label (`[A-Za-z0-9._-]`, 1..63, not starting with `.`); 422 a bad body or an unsafe window or offset; 409 the name exists; 507 the queue is full |
| `PUT /api/tasks/{id}/focus` | a waiting task's answer, `{"offset":N}` (the window follows) or `{"sweep":[..]}` (more crops, 12 in all): 200; 404; 409 not waiting; 422 |
| `GET /api/data` | *viewer* at the HTTP level (its `hello` carries the token); the data socket, a WebSocket (Data stream, above); 400 without `Upgrade`; 503 while two are not yet greeted |
| `DELETE /api/tasks/{id}` | 200 `{"ok":true,"was":"dropped"}` (queued or ended) or `"stopping"` (running or waiting: aborted, parked); 404 |
| `DELETE /api/tasks?state=queued` | 200 `{"dropped":n}` |
| `GET /api/tasks/events?since=rev` | *viewer*; SSE, `id:` the event's number: `event: queue` (the snapshot, as `GET /api/tasks`), `event: session` (`{rev, has_controller, epoch}`), `event: line` (`{id, text}`: a task's progress in the `progress ...` grammar (libft/core/ft_progress.h: `progress calibration k/n` for the calibration floods, then `progress lines k/n` for the image's), and its scanner's words); without `since` or `Last-Event-ID`: the latest queue and session events first; a `: keepalive` comment while nothing happens; one controller stream (a newer one takes over, the older ends) and two viewers' (a third: 503) at a time |
| `GET\|PUT /api/focus.txt` | the lens model; PUT checked with libft (422), used from the next task on (a running task keeps its curve); GET 404: none (the built-in curve). `# scanner <id>` names the scanner it belongs to: the scan server writes that line in `focus.txt`, `dmax.txt` and `focusmap.txt` once the scanner is known, and with another scanner connected the file counts as none (logged) until new data replaces it |
| `GET\|PUT /api/dmax.txt` | the Dmax the page measured from the calibration lines (one row per optical scale, `libft/science/ft_dmax_text.h`); PUT checked with libft (422); GET 404: none measured yet (the page shows #N/A) |
| `GET\|PUT /api/faulty.txt` | faulty CCD pixels the scanner does not list itself: one a line, the CCD pixel and then its channels (`2710 g`; `r`, `g`, `b`, several as `gb`, none for all three), `#` starts a comment, 64 at most; pixels are numbered as in the scanner's own Faul Pixs table: column `c` of a window at bin 1 that starts at `x` is pixel `x + c + 143` (`libft/science/ft_faulty_pixels.h`); PUT checked with libft (422 with the line's number, the stored list stays), an empty body clears it, used from the next task on (a running task keeps its list); GET 404: none stored. `# scanner <id>` names the scanner the list belongs to: the scan server writes it when a list has none and the scanner is known, and with another scanner connected the list is not used (logged). `# ignored <pixel> <channels>` is a pixel the user does not want suggested |
| `GET\|PUT /api/darklevels` | the dark levels of earlier scans, by which the page and `qx` find pixels to suggest (`libft/science/ft_dark_history.h`), 16364 bytes at most; the scan server only keeps them: the client that receives a scan's records measures its calibration, and puts the new history once no task runs. PUT 409: a task runs, try again after it; 422: not such a history. GET 404: none stored |
| `GET /api/ledger` | *viewer*; the last 4 tasks that ended (and ran), oldest first: `[{"boot":B,"id":7,"scan":H,"kind":"scan","frame":3,"result":"done","reason":"","whole":true}]` (scan: the task's strip label's FNV-1a 32-bit hash; frame: its first frame, 0 for a preview; id: its low 16 bits; whole: its window was scanned to its end). RAM only: empty after a restart |
| `GET\|PUT /api/focusmap[?store=1]` | the focus map, text (chunked: a record a piece; `focusmap.h`); PUT merges lines, all or none: 200 `{"ok":true,"changed":n}`; 400 a bad line; 507 full. Kept in RAM, written whole to `focusmap.txt` at a job's end and on a clean stop; `store=1` (a restore) writes it at once too: 500 when that store fails (still merged; `dirty` and `store_failed` set) |
| `DELETE /api/focusmap` | empties the focus map and writes it to `focusmap.txt` at once: 200 `{"ok":true}`; 500 when the store fails (empty in RAM; `dirty` and `store_failed` set) |
| `GET /api/focusmap/status` | `{"state":"missing\|loaded\|corrupt","records","dirty","store_failed"}` (state: how the map started) |

## Linux

`make` builds `ftwebd` (SG_IO); `make ftwebd_simulated` the same on the
simulated scanner (`sancho/simulated/simulated_scanner.c`), which
`tests/test_ftwebd.py` drives. The fake's own parts (setup portal,
`--setup-flash`, the `FTWEBD_SIMULATED_*` knobs, the synthetic microcode)
live in `test/ftwebd_simulated.c`, a variant of `ftwebd_main`; `make test` runs the JSON reader's own
tests. A local run without a scanner:

```
make -C quixote/engine www && make -C sancho/posix ftwebd_simulated
mkdir -p /tmp/run && cd /tmp/run
FTIO_FAKE_DEVS=micro-scan <repo>/sancho/posix/ftwebd_simulated --www <repo>/quixote/www
```

`http://127.0.0.1:8080/` then (the fake is plain; `--tls` for https).
