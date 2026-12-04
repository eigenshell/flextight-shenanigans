# Feature map

A map of features. Kinda self explanatory. 
Element ids (`#scan`) are where a page driver clicks.

The client has four screens on the left rail, chosen by the URL hash:
Scan `#`, Review `#s=<scan id>`, Library `#lib`, Setup `#settings`.

## Before any screen

| Feature | How to reach it | Works when |
|---|---|---|
| Wi-Fi setup | Sancho's own access point, captive portal page "Sancho setup": choose network, password, optional name, Join | "Sancho is on your Wi-Fi", Finish; the page then loads from the home network |
| Microcode step | Shown instead of every screen while the scanner has no microcode: "Choose MICROCOD.3XX…" (`#mc-pick`) | the file is accepted, the step closes and the Scan screen opens |
| One controller | The first page to open controls the scanner; any other is a viewer ("viewer" in the header) | a viewer's "Take over" (`#tko`) makes it the controller; the other page turns viewer |

## Scan (`#`)

| Feature | How to reach it | Works when |
|---|---|---|
| B Film | Holder (`#holder`, "Autodetect" reads the holder's barcode) and emulsion (`#em`) | both remembered on the next visit |
| C Library | Card C: "Choose…" a folder, "Create library here", "Allow access" | the card names the library folder; SCAN can be pressed |
| D Resolution | Eight tiles (1220-6300 ppi) with MP and measured Dmax (`#N/A` until a preview measured it) | the chosen tile stays pressed and is remembered |
| SCAN | `#scan` | a new scan in the library, its preview starts, the Review screen opens |
| E Recent scans | Table under SCAN; "continue <scan>" link above it | a row or the link opens that scan's review |

## Review (`#s=<scan id>`)

| Feature | How to reach it | Works when |
|---|---|---|
| Live preview | Opens after SCAN; "Preview again" (`#again`) | the strip fills in left to right; frames appear one by one as each is found |
| Frame decisions | One frame at a time: Confirm (`#ok`, Enter), Skip (`#skip`, x), back to pending (Backspace), prev/next (arrows) | the frame's state shows in the strip; confirmed frames queue for the full scan |
| Frame edits | Crop on the frame, Split (`#sp`) / Merge (`#mg`), turn left/right, name, 1:1 zoom (`#zm`), Invert strip (`#inv`) | the frame redraws; Undo (`#un`, Ctrl-Z) / Redo (`#rd`, Ctrl-Shift-Z) restore it |
| Colour | C/M/Y/D up and down per frame (keymap), reset (0) | the frame's print changes; each frame is balanced on itself |
| Film and paper | "Film" and "Paper" selects in the review | every frame reprints with that film/paper (strip-wide) |
| Per-frame resolution | resolution up/down per frame (keymap), focus peek (m) | the frame shows its own ppi; the peek shows a focus crop before its window |
| Fastest or Dmax | "Fastest" (`#ffast`) per frame; off by default | on: the frame scans binned on the sensor (fastest, less Dmax) in a window of its own; off: on the fewest pixels the optics allow (most Dmax) |
| Dust removal | Automatic on the preview and every full scan | dust gone from the preview; before/after in the library editor |
| Jobs | J Jobs card: Stop (`#stop`), Clear queue (`#clr`), retry of failed frames | each confirmed frame scans, its files land in the library folder |
| Rescan on crop change | Changing the crop of a scanned frame asks: Rescan (R) / Keep old crop (K) / Cancel (Esc) | the frame scans again, or keeps its file |
| Keymaps | "?" or "/" shows the keys; "Keyboard layout" selects qwerty or dvorak | the hints beside the controls change with the layout |

## Library (`#lib`)

| Feature | How to reach it | Works when |
|---|---|---|
| Library viewer | Rail "Library", or "Every scan in the library"; "Allow access" (`#vw-allow`), "Read the folder again" (`#vw-again`) | every scan in the folder shows, in scan-id (date) order |
| Editor | "Edit" on a frame: Film/Paper for the whole scan, turn, Render (`#ed-render`), Before / after (`#ed-cmp`), Close (`#ed-close`) | Render writes a new JPEG from the frame's DNG; Before/after shows dust removed |

## Setup (`#settings`)

| Feature | How to reach it | Works when |
|---|---|---|
| Sancho update | U Sancho update card: version, channel, changelog; "Check now" (`#upk`), Install (`#upi`) | progress (downloading, verifying), then the page reloads on the new version |
| Settings & maintenance | S card | under construction |

## Outputs (in the library folder)

| Feature | Where | Works when |
|---|---|---|
| Scan record | `scans/<id>/scan.json` | reopening the scan restores every decision |
| Archive DNG | `scans/<id>/raw/`, one linear 16-bit DNG per frame | opens in a raw editor, no gamma |
| Print JPEG | `scans/<id>/out/`, one per confirmed frame | matches the review's print of that frame |
