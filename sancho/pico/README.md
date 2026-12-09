# The scan server on the Pico

The Pico image: the scan server, the page and its engine in one file for a
Raspberry Pi Pico 2 W (RP2350 with Wi-Fi) on the SCSI adapter board.
Once flashed it needs no other computer: browsers reach it over a USB
cable or over Wi-Fi.

## Install

You need the Pico 2 W on its adapter board, cabled to the scanner, and a
Linux machine to build on with the pico-sdk 2.2.0 and the Arm GNU
toolchain (`arm-none-eabi-gcc` on PATH).

1. Build the image. The page's engine goes into it, hence the wasi-sdk:

       eval "$(tools/site/deps.sh)"
       cmake -S sancho/pico -B sancho/build/pico -DPICO_SDK_PATH=<the pico-sdk>
       cmake --build sancho/build/pico      # sancho/build/pico/sancho_pico.uf2

2. Flash it: hold the Pico's BOOTSEL button while plugging it into the
   computer. It shows up as a drive named `RP2350`; copy
   `sancho_pico.uf2` onto it and the Pico restarts into the scan server. On Linux,
   `tools/pico/flash_when_bootsel.sh sancho/build/pico/sancho_pico.uf2`
   waits for the drive and copies. A newer image is flashed the same way
   and replaces the old one.

3. Over the USB cable: open `https://scanner.local/`. Windows 11, macOS
   and Linux need no driver for it.

4. Over Wi-Fi: with no network saved, the Pico opens its own network,
   `Scanner-XXXX`. Its password is in the Pico's USB serial log (any
   serial terminal; on Linux `tools/pico/serial_log.py 10 log.txt`
   keeps 10 seconds of it). Join that network, open
   `http://192.168.4.1/setup` and choose your Wi-Fi. Then go back to
   your own network and open `https://scanner.local/`.

The browser warns once about the Pico's self-signed certificate. The
first time, the page asks for the scanner's microcode, `MICROCOD.3XX`
(any FlexColor from 3.6.6 to 4.8.13 has it); the Pico keeps a copy in
its flash.
