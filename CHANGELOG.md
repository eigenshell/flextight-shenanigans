# Changelog

## Unreleased

### Sharper JPEGs at quality 95

- Exported JPEGs are written at quality 95 (was 90).
- The encoder picks each block's coefficients by rate and distortion
  (trellis quantisation): film scans need 7-10% fewer bytes for the
  same quality.
- White and black areas no longer ring at their edges: clipped runs are
  raised past the limit before the transform, so the decoder clips the
  ringing away.
- The block work runs on the GPU, like noise reduction: a 14 Mpix
  frame encodes in about 0.55 s in Chrome (the old encoder took 1.3-1.6
  s). JPEG export now needs WebGPU.

### Library renders and the editor

- Tiles have no Render button and no "out of date" or "rendered with
  libft …" state: a tile says rendered or not rendered, and rendering is
  done from Edit.
- A render never writes over a JPEG: the next one is out/<frame>-2.jpg,
  -3.jpg and so on, and scan.json keeps the older ones under `earlier`
  (scan schema 5). A frame already rendered with today's libft has no
  Render button any more.
- Each tile says its frame's ppi and, once known, its size in pixels
  (recorded with each new raw; older scans get it at their next render).
  The editor's title says the same.
- Edit: Reset (the reset key too) puts C/M/Y/D to 0, dust removal off and
  noise reduction back to a new scan's; rotation, film and paper stay.
  Base / current shows the base (no clicks, no dust removal) beside the
  frame as edited, in place of the dust before/after.

### One library button on Chrome for Android

- Choosing again adds to what was chosen before: a choice without the
  library's files (a sub-folder, or names without their folders) keeps
  the raws already read and says what it got. Choosing one scan's own
  folder reads that scan.

- No separate Open raws button: where the browser refuses .dng names,
  Read the folder opens the chooser that shows them, so one tap per
  visit reads the whole library.

### Raws on Chrome for Android

- Chrome on Android hides .dng files from the page's folder access, so
  the library showed every frame as raw missing. Where the browser
  refuses .dng names (only there: desktop browsers are unchanged), the
  Library tab says so and offers Open raws: choose the library folder with it once
  per visit and the raws are read from there (on the phone, nothing is
  uploaded). Renders are written to out/ as before.

### Noise reduction on the preview

- The review's preview shows each frame's noise reduction: the same
  reduction its JPEG takes, run on the GPU over the preview's 525 ppi
  with the preview's own noise profile (from its calibration), so it is
  best seen at 1:1. Ticking the box redraws the frame at once; the
  reduced copy is kept until the setting, the dust removal or the crop
  changes. A failed GPU step is said once and the frame shows without.

### The review screen in parts, no guessed waits

- `quixote/www/review.js` (4,692 lines) is split into one file per part
  of the review (`review_screen.js`, `review_queue.js`,
  `review_writer.js`, ...; `review.js` lists them), plus `landing.js`
  for the landing's deferred helpers. The code moved as it was; what
  the review shows and does is the same.
- Nothing in the review waits by guessing at time any more: scan.json
  is written one write at a time, the next once the last is through
  (no 200 ms timer); the neighbours' prints wait for the worker's last
  answer (`ftIdle`, no 100 ms poll); a frame's JPEG waits for the
  preview until the preview's own steps say it is held or never will be
  (`pvHeld`, no 2-minute poll).
- One retry policy for the page (`retry.js`): the data socket's pulls
  and the queue's event stream take their waits from it. The event
  stream, refused by Sancho, tries again after 1 s, 2 s, 5 s ... up to
  4 min (was every 2 s), starting over once it opens.

### The page waits on signals, never on a timer

- ftwebd: a request that came with its connection waited up to 1 s for
  its reply (the loop's idle look); it is answered at once now.
- scanFlush waits for a scan.json write already on its way: review()
  read the scan back before an undo's save landed.
- The landing's own code moved from index.html to landing.js: the
  first packet is 12.8 KB again (under 14 KB).
- Sancho says when its microcode step or its update changes: an event
  `changed` on its event stream (data `"microcode"` or `"update"`; an
  update's download by whole percents). The page asks again
  on it, and when the stream opens again (a restart), instead of every
  second (the microcode upload, an install) or every minute (the
  update's check). The Settings section is redrawn when the queue or
  the session changes, not every second.
- The library editor writes a frame's choices one write at a time, the
  next once the last is through (no 250 ms timer), as the review does.
- A spool has one owner in the browser: the Web Locks API holds each
  spool file for the run that has it, across tabs. A reloaded page's
  run takes the file as soon as the old one is gone (no 3 s of 100 ms
  retries); a second tab on the same strip waits for the first and says
  so. Only `stream.js` lists or removes spools.
- The two kinds of timer left live in two modules: `retry.js` (the retry
  policy's waits) and `clock.js` (times the user sees: the start
  countdown, a retry's seconds on screen). `quixote/lint-timers.sh`
  refuses a bare `setTimeout`, `setInterval`, `requestIdleCallback` or
  `sleep()` anywhere else in the page and names the signal to use; CI's
  hygiene job runs it, and `make test`.

### Each frame balanced on itself, the strip on the strip

- A frame's print takes its own balance (exposure and tint measured
  from the frame alone): the review's preview, the scan-time JPEG (from
  the frame's preview crop), the library's Render and editor (from the
  frame's DNG). A dark or snowy frame comes out exposed for itself, and
  the preview you click on is the print its JPEG gets. Before, the
  JPEGs took the whole strip's balance while the review showed each
  frame's own, so odd frames came out very different.
- The live strip (Invert) keeps the whole strip's balance: it still
  shows which frames are over- or underexposed.
- Render reads the DNG twice: once to measure the frame
  (`ftw_render_measure`), once to print it. `raw/strip.dng` no longer
  prints frames. A Render of an unchanged recipe is near the scan-time
  JPEG, not equal (its balance came from the preview's crop).

### Sancho on the Pico: the server firmware

- `sancho_pico` (`sancho/pico`, CMake) is Sancho standalone on a Pico 2
  W: Wi-Fi (the setup AP and its portal as before, then the station),
  HTTPS on port 443 with the page inside the image (gzipped at build
  time from `quixote/www`, 537 KB, revalidated by ETag), Sancho's whole
  API and its task queue, `https://sancho.local/` by mDNS, port 80 a
  redirect to https. Not yet on a scanner (the bus bring-up is next):
  the scanner is looked for at boot and before each task, as ftwebd
  does.
- Two cores, no RTOS: core 0 runs one loop (USB, the radio and lwIP,
  the server, the API's watchdog and pump), core 1 the queue's executor
  and all SCSI, each on a stack of its own; `sc_thread` has an RP2350
  side (`sc_thread_pico.c`). Flash writes pause core 1.
- HTTPS: mbedTLS 3.6, TLS 1.2, ECDHE-ECDSA-AES128-GCM; a self-signed
  P-256 certificate made at first boot from the TRNG and kept in flash,
  naming 192.168.4.1, sancho.local and the station's address (made again
  when that changes); session tickets. Four connections at once, a
  browser's others wait their turn.
- What ftwebd keeps as files is kept as flash records (`sc_pico_store`,
  0x3A0000..0x3C0000): focus.txt, dmax.txt, the focus map, the key and
  certificate; the microcode in the data partition as before, read in
  place.
- The USB port prints the log (`cat /dev/ttyACM0`); a status line every
  minute (heap, both stacks, connections).
- The old firmware (USB bridge, setup, microcode step) builds as
  `sancho_pico_bridge`.
- The firmware's build makes the page's `ftweb.wasm` first (a stale one
  lacked what the page's newer JS calls). `sancho/pico/fresh_uf2.py`
  makes a UF2 that also blanks the store and the data partition: a unit
  from scratch, flashed by copying it onto the BOOTSEL drive.
- ftwebd's connections run on libsancho's `sc_conn` (each connection's
  HTTP as a state machine, from `loop.c`): the Pico's server is the same
  code.

### Sancho fits a Pico 2 W's RAM; its HTTP is portable

- ftwebd's static RAM (.bss + .data) is 221 KB, from 2.2 MB: the event
  ring holds 64 lines and streams its snapshot a task at a time, the
  data ring is 128 KiB and sends records in 8 KiB parts, and no image
  or text is kept whole (the focus map's file, the microcode).
  `make -C sancho/server test` fails when it grows (`ram-budget`,
  `tools/ram_budget.py`).
- libsancho gains the server's portable parts: `sc_http` (a request's
  head parsed as its bytes come, a reply's head), `sc_ws` (WebSocket
  frames), `sc_body` (the JSON), `sc_api_reply` (a reply the transport
  pulls a buffer at a time: fixed, in pieces, chunked, or a stream),
  `sc_events` (the event stream's ring), `sc_caps` (the long-lived
  connections' pool, never waiting) and `sc_api` (every route's handler,
  the session lock and its watchdog, the event stream and the data
  socket as state machines the transport feeds and pulls, over what a
  platform gives it: `sc_platform.h`). The Pico's server will run the same code;
  ftwebd's own routes are the microcode's and, in ftwebd_fake, the
  portal's and the update's. Sancho's own log lines say `sancho:`.
- ftwebd is one poll loop (`sancho/server/loop.c`, the Pico's model): no
  thread per connection; TLS is stepped without waiting; the executor's
  events and records, and the queue's changes, wake it through a pipe;
  the watchdog and the event pump are steps of its tick. All SCSI is
  the executor's: the microcode's upload after a POST is its next job
  (`sc_queue_post_job`), no thread of its own.
- The page, after its take-over: the tasks of the job it ended are not
  pulled (a writer for one only failed when it stopped, and held up its
  frames' new task).
- The page handles its strip's queue only once the scan's review has
  reset its state (it replays the newest snapshot then): a reload's
  running window, pulled before that reset, was let go by it and its
  frames never written, its data whole in the spool before "Allow the
  folder and go on" (seen once ftwebd answered as fast as the Pico
  will).
- A newer data socket's hello closes the older one (4000) at once; a
  record goes out a part at a time straight from the ring (no 8 KiB
  copy of it).
- HTTP/1.1 keep-alive: a connection serves request after request (one
  TLS handshake for many) until the peer closes it or it idles 30 s.
  `GET /api/tasks` and `GET /api/focusmap` come chunked, read a task or a
  record at a time; the rest keep their `Content-Length`.

### The library edits a frame, its dust before and after

- Library: a frame's Edit (its raw there at its size, the strip's
  balance there) opens it beside its panel, both in one screen: the
  film and paper (the whole scan), C/M/Y/D, the turn, Dust removal,
  Noise reduction, Render, the frames before and after it, the review's
  keys (its preset). Every change is kept in scan.json at once; the
  frame's JPEG says "out of date" until Render.
- The frame's DNG is read once into the engine, smaller (boxes averaged
  to 2048 px on its long side; `ftw_look_begin`, `ftw_look_rows`), and
  printed as a render prints it (the strip's balance, the recipe;
  `ftw_look_print`, the rows as stored and the turn as their EXIF
  orientation, the page turning them). On a real frame its print and the
  render's thumb differ by 3.9 / 255 on average (the JPEG, the boxes).
- With dust removal the same rows go through dust.js at the DNG's own
  resolution, as its JPEG takes them, into a second copy: the print
  shows the dust removed, Before / after the frame as scanned beside it.
  The review's small pair under the frame's settings is gone.
- Prints are quicker: the screen's output colour is compiled once
  (a print's fixed cost 165 ms -> 24 ms, the review's previews too), and
  the editor keeps the resized look between clicks.

### Noise reduction per frame

- Review and the library's editor: a frame's "Noise reduction" box
  (`frames[].detail`: on = `ft_share_detail`, 1 and 2; off = 0). The
  engine takes it per frame (`ftw_detail`) for the JPEG made while the
  window scans and for a render. A frame already written gets its JPEG
  again when it changes, as with dust removal. Seen at 1:1 in the JPEG.
- scan.json v4: a JPEG's recipe says its noise reduction
  (`frames[].out.detail`); a v3 JPEG is read as made with its frame's own.

### Review in one screen

- Wider than a phone, the review is one screen: the strip bar, the
  progress, the status and the large view on the left (the view filling
  what is left of the screen's height), the frame's panel down the right
  (the number and name together, the film and paper, C/M/Y/D, the turn,
  zoom and resolution in one row); the jobs and the log below. A phone
  keeps one column.
- Under the boxes the frame's dust removal says where it is: being
  taken off the preview, off (on which GPU), or why not. The preview's
  525 ppi takes about a quarter of the dust's density off, the JPEG from
  its DNG about three quarters (notes/despeckle-lab/webgpu-check).

### The library folder, shown and kept

- Card C shows the library's folder by name in its own box (a page is
  never told where a folder is on the disk) and what it is under it. A
  folder remembered across a restart says so; Chrome asks once more
  (Allow access; its "Allow on every visit" keeps it allowed). The page
  asks the browser to keep its storage (the folder's handle).

### Dust removal only on the graphics card

- dust.js refuses a WebGPU adapter that is a CPU (SwiftShader, Mesa's
  llvmpipe: minutes a frame) and says which adapter and the Chromium
  flags for the GPU on Linux. The dust page test runs with FT_TEST_GPU=1
  only.

### Noise reduction in every JPEG, on the GPU

- A frame's JPEG gets libft's sensor noise reduction before its print
  (1 sigma, chroma 2: `ft_share_detail`; no grain reduction, no
  sharpening), both the JPEG made while its window scans and the one
  made again from its DNG (the viewer's Render, dust removal). The
  profile is the window's own, measured from its `.cal`
  (`ft_measure_noise_profile`); the JPEG's text says
  `nr_sensor=1 nr_chroma=2` (0 0 when the `.cal` gives none), and
  `frames[].detail` in scan.json the same.
- The rows run in bands as they come (`libft/science/ft_nr_stream.c`):
  128 rows each, with the 62 rows around them the a-trous shrink reads,
  so the pixels are the whole frame's, bit for bit; a JPEG's rows lag
  its lines by up to 190 rows, the rest come at its last line.
- The page does it on WebGPU (`quixote/www/gpu.js`, `quixote/engine/
  qx_gpu.c`), the engine waiting for the GPU through JSPI; `ftweb.wasm`
  has no CPU copy, so the page now needs WebGPU and JSPI (Chromium 137
  or later) for any JPEG. ftdev (native and `ftdev.wasm`) runs libft's
  C; `ftweb_cpu.wasm` (tests only) is the page's engine with it.
- Each DNG carries its window's NoiseProfile (tag 51041: S, O per
  channel, the same units as the samples / 65535), read back by
  `ft_parse_dng_header`. A DNG from before has none: it renders without
  noise reduction. The DNG's bytes change by that tag.

### Faster resize

- `ft_resize` works out each axis's filter weights once instead of per
  pixel: the same output bits, a 24 MP frame in 0.27 s instead of 4.1 s
  (the share JPEG's proxy, the page's frame views). Its scratch now holds
  the weights too (`ft_get_resize_scratch_bytes` is larger).

### Dust removal per frame, on the preview and at every resolution

- Review: a frame's "Dust removal" box (beside Focus peek, any time,
  before or after the frame is written). Ticked, the frame's preview is
  cleaned on the GPU at once and printed from the clean copy (its balance
  stays its own), with a small "as scanned / dust removed" pair under the
  box. Once the frame's DNG is whole its JPEG is made again from it, the
  dust taken off on the way; the DNG stays as scanned. Turned on or off on
  a written frame: its JPEG again. Renders go one at a time (the
  viewer's Render too).
- `quixote/www/dust.js`: a U-Net trained on dusty and hand-cleaned scans
  (6300 ppi colour negative), and on those pairs sampled as the scanner
  samples every resolution the page offers and the 525 ppi preview
  (optics at ppi x bin, one CCD pixel kept per bin across, bin lines
  averaged along); its input says the resolution. It predicts the
  density dust adds per pixel and colour; where it predicts 0.03 D or
  more (spots of 6 px and up) that density comes off, with a soft edge
  and the colour inside smoothed. Own WGSL on WebGPU (tiles of 512 px +
  48 px context, the repair in 128-row bands): about 6 s for a 56 MP
  frame on a laptop GPU, under 0.1 s for a preview frame; the same
  pixels as the PyTorch reference to 3/65535 on 35 mm, half-frame,
  XPan-like and short-band shapes.
- Measured on frames the network never saw (two folds), at every
  (ppi, bin) the page can scan and the preview: the picture away from
  dust changes on 0.1-0.3 % of pixels (the 6300-only network changed
  15 % at the preview and 14 % at 1220 ppi); dust removed 74-80 % at
  6300, 54-82 % (frame 05) and 44-76 % (frame 02) from 1220 to 4800, the
  preview's visible fibres gone. A resolution it was not measured at is
  refused.
- The weights (`quixote/www/dust.bin`, version 2: int8 with a scale per
  output channel, 0.3 M weights, 306 KB) are in git and deploy with the
  page (`.forgejo/hygiene.sh` lets our own models through by path; its
  rules are for vendor firmware, profiles, scans and traces), pinned in
  `dust.js` by SHA-256 (another file is refused). No WebGPU (or no HTTPS): the frame prints
  and renders as scanned and says why.
- A re-render reads the raw once: no SHA-256 pass over the whole file
  first (its size is still checked).
- `scan.json` schema 3: `frames[].dust` and `frames[].out.dust`; v1 and
  v2 scans are read as v3 (no dust removal anywhere), as is a v2 the dust
  page wrote before the focus search's (focus_checked dropped); written
  back as v3. The viewer says "out of date" when a JPEG's dust removal is
  not the frame's.
- `pytest -m dust`: the page test of dust on the preview (SwiftShader's
  WebGPU, minutes; needs `quixote/www/dust.bin`), out of the default run.

### The page keeps a library folder

- Card C is now "Library": the page writes into one folder it remembers
  (Chromium's File System Access), made a library by an explicit "Create
  library here" (`library.json` + `scans/`). A newer or broken
  `library.json` is said and left as it is; SCAN waits for an open
  library the page may write. The old output folder is picked anew.
- `quixote/www/library.js` reads scans as found (`scans/<id>/scan.json`
  v1, raw/out files, unknown files listed), names new scans
  `YYYY-MM-DD_NNN` and writes `scan.json` whole, never over a broken or
  newer one.
- Scans write into the library: SCAN makes `scans/<id>/` and its
  `scan.json`; the review holds the scan in memory and writes it whole
  after each change (decisions, settings, clicks, turns, names, the job,
  the detected frames, focus, holder) instead of Sancho's strip files.
  Each frame lands as `raw/NN.dng` (its size and SHA-256 in `scan.json`)
  and, with the JPEG box, `out/NN.jpg` plus a 512 px thumb in
  `out/thumbs/`, no `.jpg.txt` (the print's text is the JPEG's comment).
  The preview's end writes the strip's proxy `raw/strip.dng`, the one
  source of its balance; a recovered scan keeps it. A rescan writes
  `NN_2.*` and removes the older files once `scan.json` names the new
  ones. Undo lives in the tab only. Recent scans come from the library.
  Sancho still gets the scan's id as its strip (tasks, the barcode's
  `strip.scan`) until it stores nothing.
- The library's viewer (`#lib`, `quixote/www/viewer.js`, the rail's
  "Library"): every scan newest first, each frame's thumb and state
  (rendered, not rendered, out of date, raw missing, raw changed, not
  scanned), unknown files listed, a newer `scan.json` read only. It reads
  `scan.json` and the thumbs only, never a raw, to browse. Render (one
  frame at a time, a click) checks the raw's SHA-256 against `scan.json`
  first (another one: refused, `out/` untouched), then renders the raw in
  bands of 64 rows into `out/NN.jpg` and its thumb and records the recipe
  in `scan.json`; "Update look" renders a frame made by an older libft
  with today's.
- Engine: `ftw_render_begin/_rows/_end/_abort` (a frame's JPEG and thumb
  again from its DNG, the quick JPEG's row print, on the recipe set with
  the print setters, `ftw_job_load` and `ftw_proxy_load`),
  `ftw_sha256_begin/_update/_end`; libft's `ft_parse_dng_header` (a DNG's
  layout without its pixels); ftdev `--render` and `--sha256`.
- Sancho stores no user data: the strip store (`--strips`,
  `/api/strips`, `strip.*`, `/api/scans`) and `ledger.txt` are gone; a
  task's strip is the page's scan id, a label. The ledger is the last 4
  ended tasks, 16 bytes each in RAM (`GET /api/ledger` as JSON); task
  ids start at 1 each run, so the page keys spools and written frames by
  (boot, id). A preview's END record carries the holder's barcode
  (`holder_code=`); the page decides the holder (libft
  `ft_decide_holder`). Request bodies are capped at 16 KiB (the
  microcode's 64 KiB). Sancho's static RAM drops by ~290 KB.
- The focus map keeps no cells: an old file's cell lines (left from the
  version 1 migration) are read and dropped, never written; a PUT with
  one is refused; version 1 files no longer read. The calibration
  warning (rule b) takes every focus search result at the scale (an old
  offset line as one), 3 at least. `/api/focusmap/status` says
  `records`, `focusCalibration` `results`. Sancho's map: 223 KB -> 59 KB
  of RAM.

### Smaller codebase (94k -> 71k lines)

- No Windows build any more: ftio's Windows SCSI/host files, the
  build.bat/mingw scripts, every `_WIN32` branch and CI's windows job.
- The detailed (multi-pass) scan pipeline is gone: nothing has made its
  `_passNN.raw` input since ft's job commands went. With it the detail
  planner, the tiled TIFF writer, libft/host (ring, worker), and the job
  keys `detail`, `detail_fmt`, `detail_bw`, `keep_raw`, `ring_mb`, `pass`.
- The lut3d print module, `tools/cube2c.py`, `tools/despeckle.py`
  (despeckle lives in libft now) and the ZIP writer are gone.
- ftwebd: strip.resume, the `focus` task kind, POST /api/focusmap/save and
  HTTP Range requests are gone; the event ring keeps raw text (~1.4 MB
  instead of ~8 MB). ft's lab commands (maint, live poke, probes, grab,
  scanstop) live in ft/ now, not in libsancho or libft.
- The page runs one engine worker instead of two kept in step; the
  engine lost its unused per-window path (cut, measure, jpeg, display,
  zip), the in-scan band watch and the `name` call.
- Tests: Python test helpers in one conftest; Pillow instead of OpenCV.

### ftdev is the engine on files

- `ftdev` is now the page's engine on files (`quixote/engine/ftdev.c`,
  was `ftweb_cli`; `ftdev.wasm` under WASI): the streamed preview, the
  share JPEGs and archive DNGs the page makes, the Dmax measurement and
  the planner's calls. The old develop CLI (`ftdev/`: develop, `cut`,
  `export`, `stock learn`, `print`, `emulsions`, `plan`, `dmax`) is gone.
- Gone from libft with it: looks and edits, curve presets, the whole-strip
  frame detector (the streaming one stays), the file writers (PNG, the
  writer table, the whole-image DNG and its TIFF IFD, the job file through
  a stream), the whole-image and optimised-Huffman JPEG encoder (the
  stream with the standard tables stays), and the share cut and print
  steps only ftdev ran.
- The share JPEG no longer rounds its samples to 16 bits first (they
  matched ftdev's DNG): its pixels may differ by a step here and there.
- `tools/ftraw.py` and the Python tests of the old CLI are gone.

### Measured Dmax

- Dmax is measured from the calibration lines every scan reads first:
  log10(white - dark span / read noise of the dark lines), per channel
  (`libft/science/ft_dmax_cal.h`). Only the dark lines before the white
  ones count: the lamp-off lines after them carry stray light. The
  modelled Dmax (3.0 at 6300 optics + the light ratio) is gone; with no
  measurement the landing page shows #N/A.
- The page measures each fresh preview and quick-share window, keeps the
  table on the box (`/api/dmax.txt`), and the landing page shows the
  measured Dmax per ppi (the nearest measured scale carried by the
  lens's light ratio, capped at the ADC's top) with when and where it
  was measured. It now also uses the scanner's own lens (focus.txt),
  not the built-in curve.
- `ftdev --dmax-measure <scan.raw> <taken> [dmax.txt]` measures an
  archived scan and can seed a scanner's dmax.txt (one scan a call, each
  call's output the next one's dmax.txt).
- The share planner ranks bins by relative light (the same order); the
  job's bin-options comment no longer prints a modelled Dmax.

### Sancho: a task queue

- A scan is now a task: one window in micrometres at a ppi and bin, at
  a focus offset or after a focus sweep the caller scores, or the
  standard preview. Sancho checks each task against the optics' limits
  when it is added, before anything moves, and runs the queue one task
  after the other (`sancho/sc_queue.h`); the window becomes descriptor
  fields with integer arithmetic only (`sancho/sc_window.h`).
- A ledger keeps one line per ended task and per ended job, with stats
  the page adds later (`sancho/sc_ledger.h`); a failed write is
  reported, not lost.
- A session lock (`sancho/sc_session.h`): one controller at a time; a
  controller gone for 30 s during a job ends the job (the running task
  aborted, the queue cleared, the scanner parked, the unfinished tasks
  kept for a restart).

### ftwebd runs the scanner in-process

- ftwebd links libsancho and runs every scan in its own process through
  the queue; it no longer starts `ft`. It opens the scanner, uploads the
  microcode after a power-up (also when the scanner comes back later),
  parks it on stop, and writes each task's files as `ft` wrote them.
- JSON task routes (`/api/tasks`), one event stream (queue, session and
  progress lines), the ledger (`/api/ledger`, `ledger.txt`) and
  `strip.resume`. One page controls the scanner with a session token
  (`POST /api/session`, header `X-Sancho-Token`); other devices are
  viewers. See `sancho/server/README.md`.
- Removed: the batch of `ft` tasks, the old task and batch event routes,
  and the `--ft` and `--archive-ppi` options; added
  `--session-alive-ms`. The systemd unit restarts after 5 s.

### ft: the job commands are removed

- `frames`, `scan --job` and `calibrate-focus` are gone, with the code
  that planned, focused and developed jobs inside `ft`. `ft` keeps the
  scanner commands: `inquiry`, `poll`, `park`, `goto`, `move`, `scan`
  (presets and the 1000 / 1500 ppi previews), `crop`, `maint`, `live`,
  `upload` and the other bench commands. What the remaining commands
  send is unchanged.

## 1.0.0-alpha1 (unreleased)

The first numbered release. Every binary reports it: `ft --version`,
`ftdev --version` and `ftwebd --version` print `<name> 1.0.0-alpha1`,
`ftweb_cli --version` prints `ftweb 1.0.0-alpha1` (`ft --version` needs
no scanner), and ftwebd's `GET /api/status` returns
`{"version":"1.0.0-alpha1"}`. The version lives in one header,
`libft/core/ft_version.h`.

### ft, the command-line tool

`ft` (`ft/`) drives a Flextight II (Precision II) over SCSI: SG_IO on
Linux, and on Windows the same SCSI path FlexColor uses. It is a thin
CLI over Sancho; it parses arguments, plans scans with libft and writes
the files. Commands:

- `inquiry`, `poll`, `pages`, `win`, `getwin`: identity, readiness and
  status reads.
- `park`, `goto`, `move`, `stop`: motion (slow and clamped) and the
  end-of-scan descriptor.
- `scan [preset]`: preview (525 ppi), 1000, 2000 and 3f strips, plus
  whole-holder previews at 1000 and 1500 ppi.
- `crop <ppi> <x> <y> <w> <h>`: a synthesized window in mm at any
  resolution from 525 to 6300 ppi.
- `grab`: raw ReadExt blocks.
- `frames`: a preview, frame detection and a 3-point focus check, written
  as an editable `strip.job` and `strip.png`. `frames --detail neg|pos`
  plans a detailed scan (3150 or 6300 ppi, focus per frame, passes
  grouped by depth of focus). `frames --share px` plans scan-to-share
  windows.
- `scan --job strip.job`: scans a job's frames (resumable). Detailed
  jobs write DNG or TIFF while the scanner runs; share jobs write
  window scans for `ftdev cut`.
- `calibrate-focus`: fits this scanner's focus curve on a textured
  window and writes `focus.txt`.
- `maint` and `live poke`: a short whitelist of maintenance reads and
  writes, idle only. Everything else is refused.
- `upload`: the microcode upload. After a power-up, every other command
  except `inquiry` does it automatically. The microcode comes from your
  own FlexColor installation and is not shipped.

Global options: `--progress` (machine-readable progress lines for the
web server), `--probe`, `--stall`, `--microcode PATH`, `--device PATH`,
`--version`.

### Sancho and ftwebd

Sancho (`sancho/`) is the scanner bridge, the scanner-facing side:
SCSI commands, microcode upload, motion, scan streaming and the safety
checks. `ft` links it. Build checks enforce that it includes only
libft's core headers and links only libft's scanner tier: the core
units it needs (`SCANNER` in `libft/sources.mk`), checked to use no
heap, files, clock or `exit()`, and no stdio except `vsnprintf` for
error messages.

`ftwebd` (`sancho/server/`) is Sancho's web server on the scanner
machine. It serves the page and the strip folders, runs whitelisted `ft`
tasks in a batch of up to 8 queued jobs, streams their output as
server-sent events, and checks every file the page writes before it
keeps it. It is LAN only, single user, with no auth.

### Quixote, the web page

Quixote is the browser side. `quixote/www/` is the one-page web UI.
`quixote/engine/` is its engine: libft's browser-tier units compiled to
wasm (`ftweb.wasm`, built with wasi-sdk). It does the image and planning
work in the browser: previews, frame boxes, share JPEGs, print
emulsions and the job planner. `ftweb_cli` is the same engine as a
native command-line program (and as a WASI program), used by the tests.

### ftdev

`ftdev` (`ftdev/`) develops an `ft` scan on any OS:

- Dark/white correction, the scanner's defect table plus your own
  defect map, RGB realignment and the job's crop.
- Output as linear 16-bit DNG, an 8-bit preview PNG or a rendered
  positive (16-bit sRGB PNG).
- `ftdev detail` re-develops a kept detailed-scan pass into DNG or TIFF.
- `ftdev bench` measures whether a machine keeps up with a detailed scan.
- `ftdev cut` and `ftdev export` make the share files: a working DNG per
  frame, then a JPEG in sRGB, Display P3 or Adobe RGB with an embedded
  ICC profile, noise reduction and sharpening.
- `ftdev print`, `ftdev emulsions` and `ftdev stock learn`: print
  emulsions and looks.
- `ftdev plan` sizes a share job.

### libft

libft is the hardware-free library, now split into five layered
components:

- `core`: geometry, holders, focus, jobs, previews, frame detection,
  progress, upload and the version header.
- `codec`: PNG, TIFF, DNG, JPEG, ICC and zip writers.
- `science`: calibration, streaming, development, rendering, noise
  reduction, sharpening, looks and the print chain.
- `plan`: detailed-scan, share and job-window planning.
- `host`: the ring buffer and pass worker between the scanner and the
  disk.

A file may include only its own component or a lower one; `make -C libft
layering` checks this. Planning code that used to sit in the CLI (crop
reach, focus span, job, detail and share windows, sharpness measures)
moved into libft, with unit tests pinned to the old code's values.

### Builds

- Linux: `make` in `ft/`, `ftdev/`, `sancho/server/` and `quixote/engine/`
  (`make -C quixote/engine wasm` for the engine), with gcc or clang and
  no warnings.
- Windows: `ft/build.bat` builds a 32-bit `ft.exe` with cl or
  i686-w64-mingw32-gcc, and `ft/build_mingw.sh` runs the mingw line from
  Linux. `sancho/server/build.bat` builds ftwebd.
- CI runs on Forgejo Actions.

### Changed

- `ftpoc` is renamed `ft`. The source moved from `tools/poc/` to `ft/`,
  and the binaries are `ft`, `ft_fake` and `ft.exe`. Every message prefix
  changed from `ftpoc:` to `ft:`. ftwebd's `--ftpoc` option is now
  `--ft`, and it runs `./ft` (`ft.exe` on Windows) by default.
- The single CLI source file is split into modules under `ft/`.
- The repository is regrouped by role: `ft/`, `ftdev/`, `sancho/`,
  `sancho/server/`, `quixote/www/`, `quixote/engine/`, and libft's
  component directories.

### Removed

- The Python package (`src/flextight`: its CLI, transport, trace and
  upload code) and its tests. The Python side is now only the test
  suite and a few tools.
- `tools/xml2dtstyle.py`, the darktable style generator, and its tests.
