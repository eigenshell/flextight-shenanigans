## Sancho

** Sancho is the handler, the arbiter, the MIM **
** Sancho tells the scanner what to do, and returns an image
line by line to whoever called it. **

** Sacho is lightweight, so it can run on a RP2350 **

## One scan: `sc_run_scan` (sc_run.h)

`sc_run_scan(request, sinks, result, message)` runs one whole scan the way
FlexColor does it: page burst, Faul Pixs table, scan descriptor, hold,
200 + 50 calibration lines, start line, image lines, end descriptor x2.
Sancho sends every command; the data goes to the caller's sinks (one
function per step, with a context pointer), so the caller decides where
it lands: files (ft), RAM, a socket. Sancho opens no files and prints
nothing; its messages go to `message`.

FlexColor's captured scan setups live in `sc_run.c`
(`sc_copy_scan_template`).
