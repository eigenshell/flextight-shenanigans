# Style Guide

Write code that a beginner can read top to bottom and understand without
looking anything up. When in doubt, choose the longer, plainer version.

The examples come from our own code (sancho/, libft/core/ft_endian.c).


## 1. Names

### Use snake_case, never camelCase
`device_handle`, `inquiry_response`, `ft_read_big_endian32`.

### Say what it is, in full words
No abbreviations unless everybody knows them (`rgb`, `scsi`, `ppi`, `mm`).

| avoid | write |
|---|---|
| `h`, `buf`, `r` | `candidate`, `response_buffer`, `response` |
| `g_inq`, `g_inq_n` | `inquiry_response`, `inquiry_length` |
| `put_px`, `mm_to_idx` | `draw_pixel`, `get_index_from_mm` |
| `srb_exec`, `ioq_reap` | `io_send_command`, `io_read_queue_wait` |

### Put the unit in the name
`timeout_ms`, `origin_mm`, `length_bytes`, `position_steps`. A bare
`timeout = 3000` makes the reader guess.

### Booleans read as a yes/no question
`is_loader`, `keep_candidate`, `done_asking`.

### Functions: verb_subject
`read_users`, `write_users`, `find_and_open_scanner`, `classify_answer`,
`draw_pixel`. The name says what happens to what.

### Prefix public names with their layer
C has no namespaces: every public name shares one big pool.

| prefix | layer |
|---|---|
| `io_` | the SCSI driver and host (`sancho/core/io_scsi.h`, `io_host.h`): the OS / wire layer |
| `sc_` | Sancho, the scanner bridge |
| `qx_` | Quixote, the page |
| `ft_` | libft, shared calculations |

Helpers used inside one `.c` file only are `static` and need no prefix
(`static inquiry_answer classify_answer(...)`).

### Use the project's words
scanner = the hardware, Sancho = the scanner-side app, Quixote = the page,
libft = the shared library. Not "the box", not "poc".

Sancho and Quixote are codenames for code and commits. Whatever a user
sees says "scan server", "scan client" or "Scanner": page and portal
text, strings a build passes in (USB names), the published site, READMEs
and FEATURES.md prose (a path or identifier in backticks is fine), and
release changelog lines.

The app is called `vd_stack`, in lowercase. Flextight is the scanner's
name only: write its model in full, "Flextight Precision II".


## 2. Types

### Fixed-width integers
Use `uint8_t`, `uint16_t`, `uint32_t`, `int32_t`, `int64_t` from
`<stdint.h>`. `int` and `long` change size between Windows, Linux, the
browser (wasm) and the RP2350; these don't.

- Unsigned (`uint32_t`) for things that can never be negative: sizes,
  counts, positions.
- Signed (`int32_t`) whenever a negative number can mean an error.
  `uint32_t` can't hold -1: it silently becomes 4294967295.

### Bytes are `uint8_t`, text is `char`
Raw data (commands, scanner answers, image lines) is `uint8_t`. Text (file
paths, names, messages) has to be `char`, because every text function
(`open`, `printf`, `strcmp`) wants `char *`. Keep `char` at the edges (the SCSI driver),
so Sancho itself only handles numbers and bytes.

### `bool` for yes/no
`#include <stdbool.h>`, then `true` / `false`.

### Floating point: `float` and `double`, not `_Float32` / `_Float64`
`_Float64` doesn't compile with clang, which builds Quixote (wasm): "unknown
type name". `float` (32-bit) and `double` (64-bit) are the same size on
every platform we target. On the RP2350, `float` is the fast one.


## 3. Layout

### Two spaces, 80 columns at most
A short `if`, loop or function may stay on one line without braces, as
long as the whole line fits in 80 columns:
```c
if(name == NULL) return NULL;
```
Anything longer, or anything with an `else`, gets braces.

No space between a keyword and its bracket: `if(`, `for(`, `while(`,
`switch(`. clang-format (`.clang-format`) does the spacing.

### `if` / `else`: write the `else` only when there is a real alternative
```c
if(keep_candidate == false) {
  io_close_scanner(candidate);
}
```
Don't add an empty `else { }` just for form.

### Three or more cases: an `enum` plus a `switch`
Name the outcomes first, then handle each one. It reads like SQL's
`CASE WHEN ... END`.

```c
typedef enum {
  ANSWER_NONE,
  ANSWER_NOT_IMACON,
  ANSWER_FIRMWARE,
  ANSWER_LOADER
} inquiry_answer;

switch(classify_answer(response, response_buffer)) {
  case ANSWER_NONE:
    break;
  case ANSWER_NOT_IMACON:
    done_asking = true;
    break;
  ...
}
```
- Leave out `default:`. Then the compiler warns when a case is missing.
- `break` inside a `switch` leaves the switch, **not** the loop around it.
  To stop the loop, set a flag and test it in the loop condition:
  `attempt < 8 && done_asking == false`.

### Separate "what is it?" from "what do we do?"
A small function decides (`classify_answer`). The caller acts on the answer
(the `switch`). Each half can be read, and tested, on its own.

### Compare explicitly
`if(done_asking == false)`, `if(ft_is_loader(...) == false)`,
`if(candidate == IO_NO_SCANNER)`. Don't make the reader decode `!`.

### Declare variables where you first need them
```c
for(uint32_t attempt = 0; attempt < 8; attempt++) {
  uint8_t response_buffer[96];
```
Not all at the top of the function (that was old C89 style).

### Long calls: one argument group per line, closing bracket on its own line
```c
response = io_send_command_to_candidate(candidate, inquiry_command, 6,
  IO_FROM_DEVICE, response_buffer, sizeof response_buffer, 3000
);
```


## 4. Numbers

### No unexplained numbers
Give every number that means something a name, and let the name carry
the reason:
```c
#define SC_INQUIRY_LENGTH 96
#define SC_COMMAND_TIMEOUT_MS 5000
#define INQUIRY_ATTEMPTS_A_FRESH_DEVICE_CAN_MISS 8
```
Fixed scanner byte layouts (offsets in a reply or descriptor) get a named
offset: `response_buffer + INQUIRY_VENDOR_NAME_OFFSET`.

### Let the compiler count for you
`sizeof response_buffer` instead of repeating `96`; `sizeof inquiry_command`
instead of `6`. Change the array and everything follows.

### Casts get a reason the compiler checks
Make the reason a check, not a remark. A compile-time size check names why a
narrowing cast is safe (sancho/core/sc_connect.c):
```c
typedef char
  inquiry_capacity_fits_int32_t[SC_KEPT_INQUIRY_LENGTH <= INT32_MAX ? 1 : -1];
```
A cast that only holds inside a branch sits in a function whose name says
so (`length_of_positive_response`).


## 5. No comments

Code carries no comments. The only exceptions are the license line every
file starts with (`/* SPDX-License-Identifier: GPL-2.0-or-later */`) and
named tool directives (`clang-format off`, `NOLINT(check)`,
`eslint-disable-next-line rule`, `noqa: E501`, `shellcheck disable=SC2086`).
CI enforces this (`.forgejo/comments.py`, baseline empty): any other
comment fails the hygiene job.

Comments go stale, nothing checks them, and a comment that justifies a
shortcut turns the shortcut into a pattern the next change copies. Put
what a comment would have said where the compiler or a check sees it:

- **Why** goes into a name: a constant
  (`INQUIRY_ATTEMPTS_A_FRESH_DEVICE_CAN_MISS`), a function
  (`read_top_level_names_or_none_when_unparsable`), an enum value.
- **A C trick** goes into a small helper whose name says what it does:
  `append_byte_big_endian(value, byte)` instead of a remark above
  `(value << 8) | byte`.
- **A struct field** says what it holds in its name and type:
  `io_scanner_handle device_handle`, `uint8_t inquiry_response[96]`.
- **A rule** ("never X here") becomes a check: a compile-time assert, a
  test, a lint rule or a script under the component's `test/` (section 7).
- **A deliberate choice keeps its behaviour.** When removing a comment
  that explains why something is done, move the reason into a name; never
  drop the behaviour to get rid of the comment.

Design notes, plans and specs live outside the code (notes/, not in git).


## 6. Functions and files

### Function arguments
- Every argument has a meaningful name (also in the header).
- Arguments with default values go last.

### One star is usually enough
- Pass `thing *name` when the function has to change the caller's variable
  (`sc_close_scanner(&scanner)` resets its handle).
- Pass `const thing *name` when it only reads.
- If a function produces one small struct, just return it:
  `scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
  sc_inquiry_report* report, sc_message_function* message);`.
- `**` (a pointer to a pointer) only when the function itself allocates
  memory for the caller. That's rare here.

### `(void)` for "no arguments"
`int32_t sc_poll_scanner_ready(void);`. Empty `()` means "unknown arguments" in
older C.

### "Nothing found" is a value, not a crash
Use one clear marker value (`IO_NO_SCANNER`) and say in the header which
value means failure. Library code (libft, Sancho) **never prints and
never calls `exit()`**: it hands the result back, and the caller decides
what to tell the user.

### Failing: -1 and a message; a question: `bool`
A function that can fail returns `int32_t`: 0 when it worked, -1 when it
did not, with the reason in an `ft_err` (`return ft_fail(error, "...")`).
A function that answers a yes/no question returns `bool`
(`ft_is_loader`, `ft_are_positions_safe`). Don't turn "it worked" into a
`bool`: every `if(f(...) != 0)` at the callers would silently flip.

Three or more outcomes get an `enum`, as in section 3. When an old `int`
result grows into one, give the enum values the old numbers
(`FT_NOISE_OK = 0`, `FT_NOISE_CLAMPED = 1`, `FT_NOISE_NONE = -1`), so no
caller changes meaning.

### Closing is always safe
A close or free function does nothing when there's nothing open, and resets
the handle afterwards, so callers can always call it at the end.

### One file, one job
If the sentence that describes a file needs "and", it's two files. Sancho is
split by job: `sc_connect.c`, `sc_microcode_upload.c`, `sc_motion.c`, ...

### Headers hold only what other files need
Types and helpers used by one `.c` file stay in that file. A header has:
the SPDX line, an include guard named after the file (`SANCHO_H` for
`sancho.h`), its includes, public types and public functions.

### Include order
Standard headers first (`<stdio.h>`, `<stdint.h>`), then our own
(`"sancho.h"`, `"ft_upload.h"`). Each `.c` file includes its own header.


## 7. Checks

The rules above that a machine can see are enforced; follow the message
of a failing check rather than working around it.

| Check | What it keeps out | Where |
|---|---|---|
| clang-format | layout drift (fixed and committed back on branches) | `.clang-format`, CI `format` |
| comment ratchet | any comment but SPDX and named directives | `.forgejo/comments.py`, CI `hygiene` |
| hygiene | vendor data, notes, traces, scans in git; Markdown beyond READMEs, FEATURES, STYLEGUIDE, GLOSSARY, docs/agents, docs/adr and docs/webgpu.md; Python slicing calibration data at a fixed line; private IPs, tailnet names, home paths | `.forgejo/hygiene.sh` |
| page only over HTTP | Quixote's C or scripts including, linking or naming Sancho code (a shared format is pinned by literals on both sides) | `quixote/sancho-only-over-http.sh`, CI `hygiene` |
| no codename or old app name users see | Sancho, Quixote, or Flextight for anything but the scanner, in shipped strings, build defines, the site or README / FEATURES prose | `.forgejo/codenames.py` |
| no bare timer in the page | `setTimeout` and friends outside `clock.js` / `retry.js` | `quixote/lint-timers.sh` |
| ESLint | page scripts' errors, WebGPU fallback adapters | `quixote/lint/` |
| no tick box | a native checkbox or radio in the page instead of a `tog` button | `quixote/lint/` (ESLint + `no-tick-box-in-the-shell`) |
| warnings are errors | `-Wall -Wextra -Wpedantic` in every build | CI `build`, `pico` |
| purity | heap, files, stdio, clock or exit in pure libft code | `libft/test/purity*.sh` |
| layering | includes against a lower layer only | `libft/test/layering.sh`, `sancho/test/layering.sh` |
| layer prefix | a public name without its layer's prefix (`ft_`, `io_`, `sc_`, `qx_`/`ftw_`) | `libft/test/prefix.sh`, run by each layer's make |
| contracts | a Sancho component's seam calls | `sancho/test/contract.sh`, `check-core` |
| RAM budget | the Pico's static RAM | `tools/ram_budget.py` |
| Pico RAM in the image | a heap under its minimum, data linked under core 1's stack | `sancho/pico/ram_limits.ld`, every Pico link |
| RAM budget never rises | a higher `PICO_STATIC_RAM_BUDGET_BYTES` or a lower `PICO_HEAP_MIN_BYTES` than the base branch's, or the budget rule or its check removed | `.forgejo/ram-ceiling.sh`, CI `hygiene` (base branch's copy), Claude hook |
| page features | a screen or control in the feature map no longer reachable, slower than its budget, or a JS error while using it, on desktop or phone; a scrollbar inside the page; the scan screen not fitting a 16:10 laptop at 125 % and 150 % | `tools/page/features.json`, CI `page` |
| first packet | `index.html` outgrowing the first TCP packet (14 KB) | `make -C quixote/lint first-packet`, CI `lint` |
| sanitizers | memory and UB errors in every C suite | CI `sanitize` |
| fuzz seeds | Sancho's HTTP, WebSocket, body and flash-record parsers breaking a promise on a known input | `sancho/*/test/fuzz_*.c`, `make -C sancho fuzz-replay` (in `test`) |
| queue model | the page and Sancho scanning a frame twice or losing one across leave, return and reboot | `tests/tla`, CI `model` |

A correction never becomes a new line of prose in this guide. Either the
API changes so the mistake can't be written, or a check catches it and its
message says the fix, and it gets a row in this table.
