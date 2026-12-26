# Virtual Drum Stack (vd_stack/VDS)

## Install

You can run the scan server from any of the three listed platforms currently and you can then scan from a browser on any device that can reach it:

- [Linux](sancho/posix/README.md) 

- [Windows](sancho/windows/README.md)
 
- [BlueSCSI/Pico 2 W](sancho/pico/README.md)

## Reporting a problem

From the moment SCAN is pressed, the page keeps a log in the scan's folder in
your library: `scans/<folder>/scan.log`. It holds what you did, what the page
decided and measured, and every error. Attach that file to an issue: it shows
what happened without anyone having been there. Opening an older scan that has
no log yet starts one too, but it holds nothing from before that moment.

The log is never sent anywhere by itself. It contains the names you gave your
frames, the names of your library folder and scan folder and your scanner's id,
and also your browser, graphics card and time zone. Issues can be public, so
look through it first: in the Library, "Open log" shows it and "Export log"
saves it as JSON.

## How it started

Some time ago I managed to get my hands on an old 1999 Flextight Precision II
scanner that was sold as is without any guarantees for quite a reasonable price.

It took me a while to get everything working.

First of all, it didn't come with anything at all, so after scouring ebay, I managed
to find a compatible powersupply, and got a 24x36x6 transparency holder from 
https://www.filmchrome.net/

With the power supply I was at least able to verify that the machine turned on,
but not much else. It took me another while to find a suitable SCSI adapter, 
and a computer that still has the, now ancient, PCI connector that the SCSI 
adapter plugs into. 

The first SCSI card I bought was unfortunately a dud, and the second one used a
different connector (68 pin) than the cable I had laying around.
As I wasn't able to find a 68 pin hpdb to 50 pin centronics cable for a reasonable 
price, I eventually settled on an adaptec 2940AU with a 50 pin hpdb connector.

In order to get the SCSI card working on 64 bit windows, I followed the guide published on
https://www.savagetaylor.com/2018/02/11/scsi-on-windows-10-adaptec-aha-2940-adaptec-29xx-ultra-or-aic-7870-adaptec-78xx/
from which I downloaded the relevant driver 
https://www.savagetaylor.com/hw/scsi/Adaptec_AHA29xx_modified_Aic78xx_driver.zip
and installed it.

Thanks to the brilliant writeup from https://tinker.koraks.nl/photography/hold-tight-operating-an-old-imacon-scsi-flextight-precision-ii-scanner-on-windows-10-x64/
I managed to work out the last kinks in the process to getting everything working under
windows 11. Primarily on how to obtain the 64 bit driver of the scanner, which doesn't 
actually ship with the last version of the FlexColor software compatible with this scanner.

One thing I immediately noticed was that the focus had shifted, and that there was a single
pixel line that didn't respond as expected. I don't have the original focus and CCD calibration
sheets, so thats what brings us here. The fact that the software is ancient, doesn't support 
quality of life features one might expect from modern vuescan compatible scanners, doesn't have
profiles for modern film stocks producted after the turn of the millenium, can't automatically
adjust focus without a target, can't interpolate a stuck pixel on the CCD and a whole lot more 
nitpicks I have, made me wonder how complicated the whole protocol is, and if something like
this would be possible to reverse engineer and build a custsom, more modern application around.

## Build

From the top (GNU make; each directory also builds on its own, e.g.
`make -C libft test`, `make -C sancho/posix test`):

    make            # libft, sancho, sancho/posix, quixote/engine (ftdev)
    make test       # the C tests: libft (suites, purity, layering), sancho,
                    # sancho/posix (with its SG_IO mapping), the engine
    make clean
    make CC=clang   # any of the above with clang

The wasm engine needs the wasi-sdk: `make -C quixote/engine wasm`
(`quixote/engine/README.md`). The Python tests: `uv run --extra test --with
pytest pytest -q` (they build what they need, and run libft's C tests
too). Windows is cross-built with mingw-w64: `make -C sancho/windows`
(`sancho/windows/README.md`).

## Components

- `sancho/` - bridge that talks to the scanner. Holds SCSI commands, firmware upload,
  motion, scan streaming, safety checks and the task queue with its ledger and session lock. `ftwebd` links it in full. `ftwebd`, its web server, runs the page's scan tasks in the queue and serves the website.
- `quixote/` — the client side: the web page (`quixote/www/`), engine (`quixote/engine/`),
  libft compiled to wasm, which does the image work in the browser.
- `tools/spti_logger/` — the DeviceIoControl tracer used to observe the protocol.

## Disclaimers

This repository contains no Hasselblad/Imacon IP. Where the scanner needs vendor data,
like its firmware binary, `MICROCOD.3XX`, you'll have to source and extract this 
yourself.[^firmware] 

The protocol was documented by observing the traffic between FlexColor
and Precision II scanner, and by limited analysis of the software for the
sole purpose of interoperability. Descriptions are my own.

This project is not in any way affiliated with, endorsed by or supported by 
Hasselblad or Imacon. "Hasselblad", "Imacon", "Flextight" and "FlexColor" are 
trademarks of their respective owners, used here only to identify the hardware and
software this project interacts with.

Use at your own risk: this talks to expensive, hard to replace hardware.

[^firmware]: An eventual goal is an independent reimplementation of the
    scanner firmware, so that no vendor code is needed at all.
