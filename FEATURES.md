# Feature map

A map of features. Kinda self explanatory. 
Element ids (`#scan`) are where a page driver clicks.

The client has four screens on the left rail, chosen by the URL hash:
Scan `#`, Review `#s=<scan id>`, Library `#lib` and one folder of it
`#lib=<folder>`, Setup `#settings`.

## Before any screen

| Feature | How to reach it | Works when |
|---|---|---|
| Wi-Fi setup | the scanner's own access point (Scanner-XXXX), captive portal page "Scanner setup": choose network, password, optional name, Join | "Scanner is on your Wi-Fi", Finish; the page then loads from the home network |
| Microcode step | Shown instead of every screen while the scanner has no microcode: "Choose MICROCOD.3XX…" (`#mc-pick`) | the file is accepted, the step closes and the Scan screen opens. Greyed, with the reason below it, as in Setup |
| One controller | The first page to open controls the scanner; any other is a viewer ("viewer" in the header) | a viewer's "Take over" (`#tko`) makes it the controller; the other page turns viewer |
| Control of a scanner not in use | A viewer's SCAN, or Confirm in its review; a page opened anew; another program | control is given once nothing was queued, scanning or being saved for 30 s; before that the page says "another device controls the scanner (Take over)". Confirm brings the scan's frames back, to be confirmed. If nobody asks, the page keeps control however long it is idle |

## Scan (`#`)

| Feature | How to reach it | Works when |
|---|---|---|
| Film | Holder (`#holder`, "Autodetect" reads the holder's barcode) and emulsion (`#em`) | both remembered on the next visit |
| Library | "Choose…" a folder, "Create library here", "Allow access" | the card names the library folder; SCAN can be pressed |
| SCAN | `#scan` | a new scan folder in the library, its preview starts, the Review screen opens |
| Recent scans | Table under SCAN, one row per folder, the eight last scanned, by when each one's latest preview was started; "continue <scan>" link above it | a row or the link opens that folder's review, on its latest preview |

## Review (`#s=<scan id>`)

| Feature | How to reach it | Works when |
|---|---|---|
| Live preview | Opens after SCAN or Add scan | the strip fills in left to right; frames appear one by one as each is found |
| Retry preview | "Retry preview" (`#again`), until the first Confirm in that preview | the same strip is previewed again in place; borders set by hand keep their frame and letter, and the earlier preview image stays. After "unrecognized holder" the holder list (`#againholder`) stands beside it, and the preview runs with the holder picked there. Gone once a frame was confirmed, scanned or failed; taking back the only Confirm brings it back. Greyed, its reason as the tooltip: another strip may be in the scanner, another device controls it, or something is queued, running or being saved |
| Add scan | `#add` in the header, between "new scan" and "settings", only while a scan is open in the review | a preview is added to the open folder with the open preview's holder and emulsion; its frames start on the last paper picked, as in any new scan. Greyed, its reason as the tooltip: another device controls the scanner, a scan is queued, waiting or running, this page is still saving or developing a frame, the folder is full, the latest preview or frames scanned for it are not saved to the folder yet ("preview N is not saved yet: open the scan first"), or the scan server cannot use the folder's name ("the scan server only takes folder names of up to 53 letters, digits, dots, _ and -") |
| Unscanned frames | SCAN and Add scan | confirmed frames that were never scanned, stopped and cleared ones too, go back to undecided in the open scan, in the latest preview of the folder last opened, and in every scan the scan server's task list names; scanned frames are kept |
| Empty previews | SCAN and Add scan, with a preview open or last opened that has no scanned frame | the empty preview is deleted once the scan server has taken the new one, with its folder when nothing but its log is left. After Add scan the new preview has its number. It stays when a task of it is queued or running, when a scan of it is not saved yet, or when the new preview is refused. New scan, the Library and opening another scan delete nothing |
| Other film in the holder | Opening a scan, or taking over control with one open | when the scan server's newest preview belongs to another scan, its confirmed frames that were never scanned go back to undecided ("another film may be in the holder: the frames not scanned yet are undecided again"); a reload in the middle of a scan goes on; while the task list cannot be read, nothing is undecided and nothing starts by itself ("the scan server's task list could not be read: nothing is scanned until it is") |
| Frame numbers | The strip's thumbnails and names | a frame found in a preview has a dimmer letter, its place on the strip (A, B, C). When its first image data arrives it gets the next number in the folder, which its files are named by; a skipped or cancelled frame uses none, and the frames of one pass are numbered along the film. Rescan and Retry keep the number. A frame that failed or was stopped with nothing kept gives its number back when it was the highest. A folder from an older version keeps its names; its frames not scanned yet get letters. A folder holds 99 frames, skipped ones included: a frame past that cannot be confirmed ("press New scan"), and Add scan is greyed once the next preview would start past 99 |
| Frame decisions | One frame at a time: Confirm (`#ok`, Enter), Skip (`#skip`, x), back to pending (Backspace), prev/next (arrows) | the frame's state shows in the strip; confirmed frames queue for the full scan |
| Frame edits | Crop on the frame, Split (`#sp`) / Merge (`#mg`), turn left/right, name, 1:1 zoom (`#zm`), Invert strip (i) | the frame redraws; Undo (`#un`, Ctrl-Z) / Redo (`#rd`, Ctrl-Shift-Z) restore it |
| Colour | Cyan, Magenta and Yellow sliders per frame, -15 to 15, and Density, -30 to 30 (`#keys`); a step is a third of 2.5 cc. − and + move one step, and so do the up and down arrows after a drag; these and the C/M/Y/D keys can go past the slider. Double-click for 0, reset (0) | the frame's print changes; each frame is balanced on itself. Black and white shows only Density |
| Tone | Blacks, Shadows, Highlights and Whites sliders per frame, -100 to 100 (`#keys`), − and + for one step, double-click for 0, reset (0) | the frame's print changes within the film and paper picked, in the preview, the scan's JPEG and Develop; kept when the film or paper changes. Shadows leaves the deepest black alone, Highlights the brightest white. After a slider is let go the keyboard shortcuts work |
| Copy colour and tone | "Copy to other frames" under the sliders, in the review (`#keys`) and the library editor (`#ed-keys`) | the frame's C, M, Y, D, Blacks, Shadows, Highlights and Whites go to every other frame that still has all eight at 0, in the editor to the scanned ones; rotation, name, dust removal, noise reduction and paper stay. The page says how many frames changed and how many were left with their own. JPEGs already made stay until Develop. Greyed, its reason as the tooltip: every slider at 0, no other frame, or every other frame has its own. In the review one Undo takes the whole copy back, except on frames changed since; the editor has no undo |
| Film | "Film" select in the review | every frame reprints with that film (strip-wide); a frame whose paper cannot print it goes back to "No paper" |
| Paper | Per frame: the "Paper" select in the review (`#ppaper`) and the library editor (`#ed-paper`) | a pick changes that frame alone, in the preview, the scan's JPEG and Develop. The frames of a new scan and a frame drawn by hand start on the last paper picked in this browser ("No paper" before any pick, or when it cannot print the film); a frame split off keeps the paper of the frame it came from. JPEGs already made stay until Develop. The inverted strip is one picture, on the paper of the frame picked |
| Resolution | Per frame only: the list beside 1:1 (`#fppi`), or resolution up/down (keymap); it holds what the holder can scan (24x217: 1220-6300 ppi, 3x6x6: 1220-3460), its tooltip the measured Dmax | a frame starts on the last resolution picked in this browser (3460 before any pick), or the nearest lower one the holder can scan; a pick changes that frame alone |
| Fast or Dmax | "Fast \| Dmax" switch (`#ffast`, `#fdmax`) per frame; Dmax by default | Fast: the frame scans binned on the sensor (fastest, less Dmax) in a window of its own; Dmax: on the fewest pixels the optics allow, each line exposed up to 1.7x longer from 2450 ppi up to capture more light (most Dmax). At 1220 ppi the frame is always Fast |
| Scan time estimate | "est" above Confirm (`#fest`) | the frame's scan time with its switch, resolution and focus probe; #N/A when an input is missing |
| Dust removal | On for every new frame; "Dust removal" (`#fdust`) per frame, or `#ed-dust` in the library editor, turns it off | dust gone from the preview and the JPEG; a frame turned off stays off, and so does one saved with it off. Where it cannot run, a new scan's JPEG is made without it and the frame says so. Base / current in the library editor; Reset there turns it on |
| Jobs | Jobs card: Stop (`#stop`), Clear queue (`#clr`) | each confirmed frame scans, its files land in the library folder |
| Scan a frame again | Jobs table: "Retry" on a frame that failed, was stopped or was cleared, "Rescan" on a finished one; "Retry all failed" (`#retryall`) from two frames to retry | the frame scans again at once, as it is set now. A rescan replaces the frame's files once the new scan is saved; one that fails or is stopped leaves the first scan. Greyed, its reason as the tooltip: the scan server's newest preview is not this strip's, its task list is unknown, or another device controls the scanner |
| Rescan on crop change | Changing the crop of a scanned frame asks: Rescan (R) / Keep old crop (K) / Cancel (Esc) | the frame scans again, or keeps its file |
| Keymaps | "?" or "/" shows the keys; "Keyboard layout" selects qwerty or dvorak | the hints beside the controls change with the layout |

## Library (`#lib`)

| Feature | How to reach it | Works when |
|---|---|---|
| Library viewer | Rail "Library", or "Every scan in the library"; "Allow access" (`#vw-allow`), "Read the folder again" (`#vw-again`) | the grid shows one cover per scan folder, last name first: one row per strip, the scanned frames' saved thumbnails side by side as they lie on the film, whichever way each frame is turned elsewhere. A frame found but not scanned leaves its place empty, a scanned one without a thumbnail shows an outline, and the strips of a folder share one scale. A cover without pictures says "nothing scanned", "cannot be read" or "made by a newer version" |
| Folder page (`#lib=<folder>`) | Click a cover; Back, or "Library" on the rail, returns to the grid | the scanned frames of all its previews, each with View; "raw missing" or "raw changed" under a frame that has none; files no record names. "Delete scan" goes to the grid, which says "deleted <folder>" |
| Editor | "View" on a frame of the folder page: Film for the whole scan, Paper for this frame, the colour and tone sliders (`#ed-keys`), turn, Develop (`#ed-render`), Base / current (`#ed-cmp`), Close (`#ed-close`), which returns to the folder page | Develop writes a new JPEG from the frame's DNG; Base / current shows the frame beside its base: no C/M/Y/D, no tone sliders, no dust removal |
| Scan log | "Open log" / "Export log" beside "Delete scan" on the folder's page; "Open a log file" (`#vw-log-file`) on the grid for one from elsewhere | Open log lists every action, decision, measurement and error of the scan by time, one short sentence each, filtered by topic and frame; the scan server's own output is hidden until "Scan server lines" is pressed. A picked line shows all its fields, what led to it and what followed. Export log saves the same as JSON. Both say when the end of the file is cut off or damaged. The file is `scans/<folder>/scan.log`, one for all previews of the folder, and is always written; both buttons are greyed for a scan without one |

## Setup (`#settings`)

| Feature | How to reach it | Works when |
|---|---|---|
| Settings & maintenance | Rail "Setup" | under construction |
| Scanner microcode | The stored version, and "Replace" or "Choose…" (`#mc-replace`) | the scan server stores the picked file. Greyed, with the reason below it, while a scan or another scanner job is queued or running or a microcode is being uploaded |
| Send the microcode | "Send to scanner" (`#mc-send`), then a confirmation. Not tried on a real scanner yet | a scanner running microcode M333 restarts into its loader without a power cycle and gets the stored microcode; one that does not come back must be switched off and on. Greyed, with the reason below it, as "Replace", and also while none is stored or the scanner does not run its microcode |
| Single-pass multi-frame scanning (experimental) | "Experimental features": tick "Single-pass multi-frame scanning" (`#single-pass`), off by default | scans the full job queue in a single pass, without restarting from the parking position and calibrating again for each frame; a frame with another resolution, width, sideways position or exposure than the one before it starts a new pass, and one at the very end of the holder gets its own. A change applies to frames queued after it |
| Determine focus | "Determine focus" (`#df-start`), Cancel beside it (`#df-cancel`) | a 35 mm holder is in, with a frame that has a picture on it; the page controls the scanner and no scan runs. The scanner makes a preview, then finds the sharpest focus at 1500, 3000 and 6300 ppi. Only when all three are found is the focus curve replaced; otherwise the line below says why it stopped and the focus curve is unchanged |
| Faulty CCD pixels | "Added by you": type a CCD pixel's number, pick red, green, blue, Add; Remove beside each (`#fp-set`); below it, the scanner's own table, read-only | the page controls the scanner and no scan runs (else the buttons are off and the line beside them says why); a change applies from the next scan. With another scanner connected the list is not used and Setup says so |
| Suggested faulty pixels | A red dot on "Setup", and there a line for each pixel with Add and Ignore | its dark level jumped twice: each time it flickers within the dark calibration lines of a scan, or has moved by more than 10 units since it last settled, is one jump, so going up and staying there is one. The line says how often, by how much at most and when last (binned scans are not checked); nothing is repaired until it is added, and an ignored pixel is not suggested again |

## Outputs (in the library folder)

| Feature | Where | Works when |
|---|---|---|
| Scan record | `scans/<folder>/preview1.json`, `preview2.json`, one per preview | opening the folder shows its latest preview with every decision restored; an older folder keeps its `scan.json`, which is its preview 1 |
| Raw DNG | `scans/<folder>/raw/`, one linear 16-bit DNG per frame, named by preview and frame (`1_01.dng`, `2_13.dng`); an older folder keeps names like `01.dng` | opens in a raw editor, no gamma |
| Preview DNG | `scans/<folder>/raw/preview1.dng`, `preview2.dng`, the whole strip of each preview (an older folder: `preview.dng`) as the scanner previewed it, linear 16-bit | opens in a raw editor at the preview's own size and ppi (35mm: 666 px across at 525 ppi) |
| Print JPEG | `scans/<folder>/out/`, one per confirmed frame | on a hardware GPU (docs/webgpu.md): matches the review's print of that frame |
