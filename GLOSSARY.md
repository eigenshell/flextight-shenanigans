# flexcolor_decomp

Replacement for the Imacon Flextight scanner's control software. Covers the
scanner hardware, the bridge that drives it, and the browser page that
users work in.

## Systems

**Scanner**:
The Imacon Flextight film scanner hardware.
_Avoid_: device, box, unit

**Sancho**:
The scanner-side bridge: the program on a Pico or PC wired to the scanner that
talks to it, streams scan data, and serves the page.
_Avoid_: the box, poc, bridge server

**Quixote**:
The browser page and its wasm engine, where a user sets up, reviews, and prints scans.
_Avoid_: UI, frontend

**libft**:
The shared C library that holds the image, print, and job logic used by Sancho and Quixote.
_Avoid_: core, common library

**Output buffer**:
The bytes one Quixote engine call hands back to the page: a reply text, JPEG or DNG bytes, or pixels. Owned by one `qx_out`.
_Avoid_: out, scratch, reply buffer

## Film and holder

**Holder**:
The carrier that holds film strips in the scanner.
_Avoid_: tray, slide

**Strip**:
A length of film in one holder, scanned as one unit.
_Avoid_: roll

**Frame**:
One image area on a strip.
_Avoid_: exposure, picture

**Focus map**:
The per-holder record of focus positions across a strip.
_Avoid_: focus table

**Focus verdict**:
What the focus module concludes from a sweep, a scanned window or the focus map: next crop, peak found or no focus (with why), soft or sharp, trusted or not. Focus only judges; the caller decides what to scan next.
_Avoid_: focus decision, focus result

**Dmax**:
The maximum density the film reaches, measured to set the scan's exposure range.

## Scanning

**Job**:
The set of frames and settings to scan or print, written to a job file.
_Avoid_: project, batch

**Scan**:
One acquisition run of the scanner over the frames of a job.
_Avoid_: capture, read

**Microcode**:
The firmware on the scanner's controller.
_Avoid_: firmware (for the scanner controller only)

## Printing and looks

**Emulsion**:
A film stock's colour response, used to render a scan to a print.
_Avoid_: film, stock

**Film profile**:
A stock's look: the emulsion settings that give its characteristic colour.
_Avoid_: preset, LUT

**Paper**:
The photographic paper a print is made on.

**Clicks**:
The Cyan, Magenta, Yellow, and Density filter adjustments (C, M, Y, D) that set a print's colour.
_Avoid_: filter values, steps

**Look**:
The tone and colour settings applied to a frame in the editor.
_Avoid_: grade, filter

## Holder codes

**Holder code**:
The barcode on a holder that identifies it to the scanner and to the job.
