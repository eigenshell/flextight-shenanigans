# flexcolor_decomp

Replacement for the Imacon Flextight scanner's control software. Covers the
scanner hardware, the software that drives it, and the browser page that
users work in.

## Systems

**Scanner**:
The Imacon Flextight film scanner hardware.
_Avoid_: device, box, unit

**Sancho**:
The software that runs the scanner and serves Quixote. It is one program, the
same on every platform. Codename, not a product name: users read "scan server".
_Avoid_: the box, poc, bridge, bridge server, ftwebd

**Platform**:
What Sancho runs on: Linux, Windows, the Pico (RP2350), or the browser (a
try-it demo with a simulated scanner). A platform holds only the bare minimum Sancho needs
to run on that machine (clock, network, storage, threads, the SCSI bus) and
never decides anything about scans or the page; Sancho behaves the same on
every platform.
_Avoid_: server, port, target

**Pico image**:
Sancho built for the Pico: the one file flashed to the board. A new build
replaces the old one; there are no variants per link.
_Avoid_: firmware, Wi-Fi firmware, USB firmware

**Link**:
How a browser reaches Sancho: Wi-Fi, a USB cable, Ethernet. Sancho serves the
same Quixote over each and behaves the same whichever one is used; each works
on its own, and a page stays on the link it was opened on. Anything that
forwards it further (a proxy, a VPN) is outside Sancho.
_Avoid_: USB mode, Wi-Fi mode, USB firmware

**SCSI adapter**:
The board or card that joins a platform to the scanner's SCSI bus: the
Adaptec card on Linux and Windows, the adapter board on the Pico.
_Avoid_: bridge, interface, Sancho board

**Simulated scanner**:
A software stand-in for the scanner that answers like the real one; the tests
and the browser demo run Sancho against it.
_Avoid_: fake scanner, mock, ftio_fake

**Quixote**:
The browser page and its wasm engine, where a user sets up, reviews, and prints scans.
Codename: users read "scan client".
_Avoid_: UI, frontend

**Quixote CLI**:
Quixote driven from a command line instead of the page.
_Avoid_: ft, client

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

**Holder scale ceiling**:
The highest optical scale at which a holder's whole width fits on the CCD.
_Avoid_: max scale, holder ppi limit

**Across range**:
0 to `width_mm` from a holder's near edge, the across positions every frame and window use.
_Avoid_: holder width area, crop area

**Strip**:
A physical piece of film holding one or more frames.
_Avoid_: roll

**Frame**:
One image area on a strip.
_Avoid_: exposure, picture

**Frame number**:
The number in the names of a frame's files and wherever the frame is shown, 1 to
99 in one scan folder. A frame has none until its first image data arrives. The
scan record keeps it beside the frame's place in the record, which nobody is
shown.
_Avoid_: index, n

**Frame letter**:
What a frame without a number is shown by, from its place on the strip when it
was found: A, B, C, after Z comes AA.
_Avoid_: provisional number

**Focus curve**:
The in-focus CCD and lens positions for every scale on one scanner: the one Determine focus stored on the scan server, else the motor positions stored in the scanner, else the built-in lens model.
_Avoid_: lens curve, focus baseline, optics positions

**Focus offset**:
How far the lens and the CCD, moved together, sit from the focus curve at a scale, in motor steps.
_Avoid_: tandem offset, focus shift

**Determine focus**:
The one-off run in Setup that measures the sharpest focus offset at three scales on a frame in a 35 mm holder and corrects the focus curve by it.
_Avoid_: focus calibration, lens fit, autofocus

**CCD centre**:
The CCD pixel that stays in place while the optical scale changes, counted from window x = 0. FlexColor measures it at calibration and the scanner keeps it in motor position slot 15; without a usable one it is 4000.
_Avoid_: optical axis, midline

**Motor positions in the scanner**:
Twenty numbered slots of CCD, lens and drum positions in the scanner's flash, last written by FlexColor. The scan server reads them with every preview and never writes them.
_Avoid_: flash table, parameter page

**Focus point**:
One slot of the motor positions that holds a CCD and lens position in focus at one scale; FlexColor's focus curve is the lens fit through four of them.
_Avoid_: calibration point, control point

**Strip focus**:
The focus peak found for each frame of one strip, kept with the scan; where the next frame's focus starts.
_Avoid_: focus history

**Focus probe**:
Scanning one band of a frame at several focus offsets to find the offset where it is sharpest.
_Avoid_: focus peek, sweep, focus search, focus run

**Focus verdict**:
What the focus module concludes from a focus probe: next crop, peak found, or no focus (with why). Focus only judges; the caller decides what to scan next.
_Avoid_: focus decision, focus result

**Dmax**:
The maximum density the film reaches, measured to set the scan's exposure range.

## Scanning

**Job**:
The set of frames and settings to scan or print, written to a job file.
_Avoid_: project, batch, job (for a function Sancho's queue runs)

**Task**:
One piece of a job sent to Sancho's queue: a preview, or one scan of a set of
adjacent frames. Tasks run in the order they were added, and more can be added
while one scans. A task is checked when added, may wait for an answer, and
ends done, failed, or deleted.
_Avoid_: job, request

**Scan**:
One pass of the scanner over a set of adjacent frames on a strip, at the
resolution and settings they share; afterwards the page cuts it into frames.
_Avoid_: capture, read, share scan, archive scan

**Scan record**:
What a preview keeps on disk next to its frames: each frame's raw file and its
size, the strip's whole preview, and its print choices. A scan folder holds one
per preview, so several when previews were added. Quixote reads it back to open the scan.
_Avoid_: scan.json, stored scan, scan metadata

**Scan log**:
The file scan.log in a scan folder: what the user did, what Quixote decided and
measured, and every error, in order. Each line names the earlier lines it came
from. One per folder, shared by all its previews.
_Avoid_: history, journal, verbose log (the page's live text)

**Faulty pixel**:
A CCD pixel that reads wrong and is repaired from its neighbours in every scan:
one in the scanner's own table, or one the user added to the scan server's list.
Any other is only suggested.
_Avoid_: stuck pixel, dead pixel, hot pixel, defect

**Dark level**:
What a CCD pixel reads in the calibration lines taken in the dark, compared with
the pixels beside it.
_Avoid_: black level, dark current, offset

**Preview**:
A quick low-resolution pass over the strip, used to find its frames and
set them up before they are scanned.
_Avoid_: prescan, overview

**Empty preview**:
A preview no frame of which was scanned, with no task still queued or running and
nothing left to save. SCAN and Add scan delete the one being left.
_Avoid_: unused preview, blank preview

**Preview frame**:
One frame cut from a preview. A single-frame holder's preview holds one; a strip's holds one per frame.
_Avoid_: thumbnail, frame proof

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
The photographic paper a frame's print is made on. Each frame has its own; the scan's paper in scan.json is only the one its new frames start on.

**Clicks**:
The Cyan, Magenta, Yellow, and Density filter adjustments (C, M, Y, D) that set a print's colour. One click is a third of 2.5 cc.
_Avoid_: filter values, steps

**Tone**:
The Blacks, Shadows, Highlights and Whites adjustments, -100 to 100 each, that change how light a frame's finished print is between its own black and white. At 0 the print is what its film and paper make.
_Avoid_: levels, curve, contrast

**Look**:
The tone and colour settings applied to a frame in the editor.
_Avoid_: grade, filter

**Strip print**:
The strip's print choices, kept as strip.print: its stock, the paper frames start on, and each frame's own paper, clicks, tone, rotation, name and noise reduction. Every frame print is made from it.
_Avoid_: print file, print state

**Frame print**:
Everything that decides how one frame prints: emulsion and paper finish, its measured balance, its clicks, tone, rotation and noise reduction. Built in one place; the screen preview and every file written for the frame print from the same one.
_Avoid_: print settings, print bundle

**Develop**:
Making a frame's full-resolution JPEG from its frame print, either while the frame scans or later from its DNG. What it makes is the developed JPEG.
_Avoid_: full-resolution render, rendering, export, render (alone)

## Holder codes

**Holder code**:
The barcode on a holder that identifies it to the scanner and to the job.

**Holder definition**:
One holder's description, kept as its own file: its preview resolution and drum-travel end. It carries no holder code; Autodetect finds only the definitions the scan server itself pairs with a holder code. Refused when a scan is asked for, the same way every time; a broken one is never dropped from the list.
_Avoid_: holder profile, holder config

**Barcode pass**:
The short pass over a holder's lead that reads its holder code before the preview, on Autodetect only.
_Avoid_: detection pass
