# ft

`ft` is the command-line tool for the Flextight II (Precision II). It is
a thin CLI over Sancho, the scanner bridge (`sancho/`): Sancho talks to
the scanner, and `ft` parses arguments, plans scans with libft and writes
the files. Normally `ftwebd` (`sancho/server/`) drives it: the web server
runs whitelisted `ft` tasks and streams their progress to the page.

## Build

    make             # Linux: ./ft (SG_IO, ftio/io_scsi_posix.c)
    make test        # hardware-free tests (sg result mapping, ft_fake)
    build.bat        # Windows: ft.exe, 32-bit (cl or i686-w64-mingw32-gcc)
    ./build_mingw.sh # ft.exe from Linux, with build.bat's mingw line

`make` builds libft first. Run `ft` without arguments for the full usage
text. The Windows box has no make, so build.bat lists the sources by hand;
`tests/test_libft.py` fails when its lists drift from the Makefile,
`sancho/sources.mk` and the libft units ft links.

## Commands

    inquiry  poll  win  getwin  park  goto  move  stop  pages  grab
    scan [preset] [-n lines] [-y line] [-f frame] [-h hold_s] [-o file]
    crop <ppi> <x> <y> <w> <h> [-b bin] [-n lines] [-h s] [-p ccd,lens]
    frames [--film neg|slide] [--ppi n] [--sprockets yes|no]
    frames --detail neg|pos --ppi 3150|6300 [--select 1,3-6]
    frames --share px [--select 1,3-6]
    scan --job strip.job [-h s]
    calibrate-focus <x> <y> <w> [-h s]
    maint io | mem | peek | dump-flash
    live poke <hexoff> <hexbytes> [settle_ms]
    upload [file]

Global options: `--progress`, `--probe`, `--stall`, `--microcode PATH`,
`--device PATH` (the usage text says which commands use them).
`ft --version` prints the release and needs no scanner.

Close FlexColor first: the scanner opens exclusively. After a power-up
the scanner answers as its loader, and `ft` uploads the microcode
(`MICROCOD.3XX` from your own FlexColor installation) before the command.

## Linux

`ft` opens only the `/dev/sgN` whose vendor is Imacon (`--device PATH`
picks one), exclusively, and needs access to that node (root on a stock
system).

## Maintenance writes

`ft maint` sends only a short whitelist of maintenance writes and memory
reads, and only while the scanner is idle; everything else is refused.
Everything it can change lives in RAM: power-cycling the scanner and
`ft upload` restore the stock state. Read a write back with `maint peek`
and run a short preview before going further.
