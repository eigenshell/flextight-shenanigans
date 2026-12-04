# ft

`ft` is the CLI tool for VDS. Sancho communicates with the scanner and `ft` parses arguments and writes the files. It has no strip-scanning commands; those live in ftwebd.

`ftwebd` does strip scanning (previews, focus, share and archive windows) through Sancho's queue.

Bench-only commands in `ft` (maint, live poke, grab, getwin, scanstop, --probe, --stall) send their own packets and stay out of Sancho.

## Build

    make             # ./ft (SG_IO, ftio/io_scsi_posix.c)
    make test        # hardware-free tests (sg result mapping, maintenance
                     # packets, ft_fake)

`make` builds libft and libsancho first. Run `ft` without arguments for
the full usage text.

## Commands

    inquiry  poll  win  getwin  park  goto  move  stop  pages  grab
    scan [preset] [-n lines] [-y line] [-f frame] [-h hold_s] [-o file]
         [--line-period-byte v]
    crop <ppi> <x> <y> <w> <h> [-b bin] [-n lines] [-h s] [-p ccd,lens]
    maint io | mem | peek | dump-flash
    live poke <hexoff> <hexbytes> [settle_ms]
    upload [file]

Global options: `--probe`, `--stall`, `--microcode PATH`, `--device
PATH` (the usage text says which commands use them).
`ft --version` prints the release and needs no scanner.

Close FlexColor first, as the scanner opens exclusively. After restarting
the scanner answers as its loader, and `ft` uploads the microcode before the command.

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
