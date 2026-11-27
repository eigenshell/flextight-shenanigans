# ft

`ft` is the command-line tool for the Flextight II (Precision II). It is
a thin CLI over Sancho, the scanner bridge (`sancho/`): Sancho talks to
the scanner, and `ft` parses arguments and writes the files. It is the
bench tool: identity, motion, single scans and crops, maintenance and the
microcode upload. Strip scanning (previews, focus, share and archive
windows) is `ftwebd`'s (`sancho/server/`), which runs Sancho's task queue
in its own process; `ft` has no job commands.

The bench-only commands send their own commands and keep them out of
Sancho, which carries only what a scan needs: `maint` (`cmd_maint.c`,
whitelisted packets in `maint.c`), `live poke` (`live.c`), `grab`,
`getwin` and `scanstop` (`cmd_scanner.c`), and `--probe` / `--stall`
(`hooks.c`, run as Sancho's flood hook).

## Build

    make             # ./ft (SG_IO, ftio/io_scsi_posix.c)
    make test        # hardware-free tests (sg result mapping, maintenance
                     # packets, ft_fake)

`make` builds libft and libsancho first. Run `ft` without arguments for
the full usage text.

## Commands

    inquiry  poll  win  getwin  park  goto  move  stop  pages  grab
    scan [preset] [-n lines] [-y line] [-f frame] [-h hold_s] [-o file]
    crop <ppi> <x> <y> <w> <h> [-b bin] [-n lines] [-h s] [-p ccd,lens]
    maint io | mem | peek | dump-flash
    live poke <hexoff> <hexbytes> [settle_ms]
    upload [file]

Global options: `--probe`, `--stall`, `--microcode PATH`, `--device
PATH` (the usage text says which commands use them).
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
