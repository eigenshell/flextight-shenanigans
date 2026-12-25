# The scan server on Windows

`ftwebd.exe`: the scan server on a Windows PC with the scanner on its SCSI card,
the same program as on Linux and the Pico. It talks to the scanner the
way FlexColor does: the 44-byte SRB through `scsiscan.sys`
(`\\.\Scanner0` to `\\.\Scanner15`), so whatever lets FlexColor see the
scanner lets the scan server see it. That SRB carries 32-bit pointers, so
`ftwebd.exe` is a 32-bit program, as FlexColor is; it runs on 64-bit
Windows 10 and 11.

## Install

You need the PC set up so FlexColor sees the scanner: the SCSI card's
driver (for 64-bit Windows, the modified Adaptec driver the main README
links) and the Imacon scanner driver, which lists the scanner under
Imaging devices.

1. Build the folder on Linux or WSL, with mingw-w64 (Debian:
   `gcc-mingw-w64-i686`; Arch: `mingw-w64-gcc`):

       eval "$(tools/site/deps.sh)"        # mbedTLS 3.6 source, the wasi-sdk
       make -C sancho/windows dist         # sancho/windows/dist/ftwebd/

   `dist/ftwebd/` holds `ftwebd.exe` and `www/` (the page, with its
   `ftweb.wasm`).

2. Copy `sancho/windows/dist/ftwebd` to the Windows PC, somewhere in your
   user profile: Windows' folder permissions are what keep its HTTPS key
   private.

3. Close FlexColor (both want the scanner), then double-click
   `ftwebd.exe`. Windows Firewall asks once: allow private networks to
   scan from a phone or another PC.

4. Open `https://localhost:8080/` on that PC, or `https://<the PC>:8080/`
   from another device. The browser warns once about the self-signed
   certificate. The first time, the page asks for the scanner's
   microcode, `MICROCOD.3XX` (any FlexColor from 3.6.6 to 4.8.13 has
   it); the scan server keeps a copy in the folder. Ctrl+C or closing the window
   stops it: a running scan is aborted and the scanner parked.

## Running it

Options as on Linux (`ftwebd.exe --help` lists them). Every default is
the working folder, which is the exe's folder when double-clicked:
`www\` for the page, and the scan server's own files: `sancho.tls` (its HTTPS key
and certificate), `microcode.flash` (the microcode the page handed
over), `focus.txt`, `dmax.txt`, `faulty.txt`, `focusmap.txt` and
`darklevels.dat`.

On the PC alone, `ftwebd.exe --no-tls` and `http://localhost:8080/`
need no certificate warning: a browser treats localhost as secure.

`make -C sancho/windows` alone builds `ftwebd.exe` and
`ftwebd_simulated.exe` (the scan server on the simulated scanner, for the tests).

## Tests

`node sancho/browser/test/test_page_bridge.mjs windows` runs the page
bridge checks against `ftwebd_simulated.exe` under Wine (Wine on PATH;
`WINEDLLOVERRIDES="mscoree,mshtml="` skips Wine's installer prompts in
a new prefix). CI's `windows` job builds both programs and fails on any
warning; it does not run them.
