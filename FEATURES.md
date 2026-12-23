# Feature map

A map of features. Kinda self explanatory. 
Element ids (`#scan`) are where a page driver clicks.

The client has four screens on the left rail, chosen by the URL hash:
Scan `#`, Review `#s=<scan id>`, Library `#lib`, Setup `#settings`.

## Before any screen

| Feature | How to reach it | Works when |
|---|---|---|
| Wi-Fi setup | the scanner's own access point (Scanner-XXXX), captive portal page "Scanner setup": choose network, password, optional name, Join | "Scanner is on your Wi-Fi", Finish; the page then loads from the home network |
| Microcode step | Shown instead of every screen while the scanner has no microcode: "Choose MICROCOD.3XX…" (`#mc-pick`) | the file is accepted, the step closes and the Scan screen opens |
| One controller | The first page to open controls the scanner; any other is a viewer ("viewer" in the header) | a viewer's "Take over" (`#tko`) makes it the controller; the other page turns viewer |

## Scan (`#`)

| Feature | How to reach it | Works when |
|---|---|---|
| Film | Holder (`#holder`, "Autodetect" reads the holder's barcode) and emulsion (`#em`) | both remembered on the next visit |
| Library | "Choose…" a folder, "Create library here", "Allow access" | the card names the library folder; SCAN can be pressed |
| SCAN | `#scan` | a new scan in the library, its preview starts, the Review screen opens |
| Recent scans | Table under SCAN; "continue <scan>" link above it | a row or the link opens that scan's review |

## Review (`#s=<scan id>`)

| Feature | How to reach it | Works when |
|---|---|---|
| Live preview | Opens after SCAN; "Preview again" (`#again`) | the strip fills in left to right; frames appear one by one as each is found |
| Frame decisions | One frame at a time: Confirm (`#ok`, Enter), Skip (`#skip`, x), back to pending (Backspace), prev/next (arrows) | the frame's state shows in the strip; confirmed frames queue for the full scan |
| Frame edits | Crop on the frame, Split (`#sp`) / Merge (`#mg`), turn left/right, name, 1:1 zoom (`#zm`), Invert strip (i) | the frame redraws; Undo (`#un`, Ctrl-Z) / Redo (`#rd`, Ctrl-Shift-Z) restore it |
| Colour | C/M/Y/D up and down per frame (keymap), reset (0) | the frame's print changes; each frame is balanced on itself |
| Film and paper | "Film" and "Paper" selects in the review | every frame reprints with that film/paper (strip-wide) |
| Resolution | Per frame only: the list beside 1:1 (`#fppi`), or resolution up/down (keymap); it holds what the holder can scan (24x217: 1220-6300 ppi, 3x6x6: 1220-3460), its tooltip the measured Dmax | a frame starts on the last resolution picked in this browser (1730 before any pick), or the nearest lower one the holder can scan; a pick changes that frame alone |
| Focus peek | m, per frame | the peek shows a focus crop before its window |
| Fast or Dmax | "Fast \| Dmax" switch (`#ffast`, `#fdmax`) per frame; Dmax by default | Fast: the frame scans binned on the sensor (fastest, less Dmax) in a window of its own; Dmax: on the fewest pixels the optics allow (most Dmax). At 1220 ppi the frame is always Fast |
| HDR | "HDR" (`#fhdr`) per frame; off by default; greyed with its reason when not needed or not possible | on: the frame scans in a window of its own at the longer exposure its preview advises for the picked side |
| Scan time estimate | "est" above Confirm (`#fest`) | the frame's scan time with its switch, HDR, resolution and focus peek; #N/A when an input is missing |
| Dust removal | Automatic on the preview and every full scan | dust gone from the preview; Base / current in the library editor |
| Jobs | Jobs card: Stop (`#stop`), Clear queue (`#clr`), retry of failed frames | each confirmed frame scans, its files land in the library folder |
| Rescan on crop change | Changing the crop of a scanned frame asks: Rescan (R) / Keep old crop (K) / Cancel (Esc) | the frame scans again, or keeps its file |
| Keymaps | "?" or "/" shows the keys; "Keyboard layout" selects qwerty or dvorak | the hints beside the controls change with the layout |

## Library (`#lib`)

| Feature | How to reach it | Works when |
|---|---|---|
| Library viewer | Rail "Library", or "Every scan in the library"; "Allow access" (`#vw-allow`), "Read the folder again" (`#vw-again`) | every scan in the folder shows, in scan-id (date) order |
| Editor | "Edit" on a frame: Film/Paper for the whole scan, turn, Develop (`#ed-render`), Base / current (`#ed-cmp`), Close (`#ed-close`) | Develop writes a new JPEG from the frame's DNG; Base / current shows the frame beside its base: no C/M/Y/D clicks, no dust removal |

## Setup (`#settings`)

| Feature | How to reach it | Works when |
|---|---|---|
| Settings & maintenance | Rail "Setup" | under construction |

## Outputs (in the library folder)

| Feature | Where | Works when |
|---|---|---|
| Scan record | `scans/<id>/scan.json` | reopening the scan restores every decision |
| Raw DNG | `scans/<id>/raw/`, one linear 16-bit DNG per frame | opens in a raw editor, no gamma |
| Preview DNG | `scans/<id>/raw/preview.dng`, the whole strip as the scanner previewed it, linear 16-bit | opens in a raw editor at the preview's own size and ppi (35mm: 666 px across at 525 ppi) |
| Print JPEG | `scans/<id>/out/`, one per confirmed frame | on a hardware GPU (docs/webgpu.md): matches the review's print of that frame |
