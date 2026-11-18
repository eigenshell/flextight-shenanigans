@echo off
REM SPDX-License-Identifier: GPL-2.0-or-later
REM Build ftwebd.exe with mingw (posix threads: winlibs "posix" builds).
REM -static links winpthreads in, so the exe needs no dll beside it.
REM ftwebd runs the scanner itself: Sancho (both lists of
REM sancho\sources.mk), ftio's Windows side (io_scsi_win.c,
REM io_host_win.c) and the libft units it links, as tests/test_libft.py
REM checks against the Makefiles. No cl line: ftwebd uses pthreads and
REM dirent.h. No network output: net_win.c stands in for net.c (POSIX
REM sockets and mbedTLS) and refuses every target connect; the scanner
REM box is Debian.
REM LIBFT, FTIO, SANCHO: the repo's directories (defaults below).
if not defined LIBFT set LIBFT=..\..\libft
if not defined FTIO set FTIO=..\..\ftio
if not defined SANCHO set SANCHO=..
gcc -std=c99 -O2 -Wall -Wextra -static -I%LIBFT%\core -I%LIBFT%\codec -I%LIBFT%\science -I%LIBFT%\plan -I%LIBFT%\host -I%FTIO% -I%SANCHO% -o ftwebd.exe ftwebd.c http.c task.c body.c outputs.c scanner.c control.c focusmap.c target.c tls.c ws.c caps.c data_socket.c net_win.c %FTIO%\io_scsi_win.c %FTIO%\io_host_win.c %SANCHO%\sc_connect.c %SANCHO%\sc_commands.c %SANCHO%\sc_firmware.c %SANCHO%\sc_message.c %SANCHO%\sc_motion.c %SANCHO%\sc_stream.c %SANCHO%\sc_scan.c %SANCHO%\sc_run.c %SANCHO%\sc_safety.c %SANCHO%\sc_maint.c %SANCHO%\sc_live.c %SANCHO%\sc_window.c %SANCHO%\sc_thread.c %SANCHO%\sc_queue.c %SANCHO%\sc_ledger.c %SANCHO%\sc_session.c %SANCHO%\sc_focusmap.c %SANCHO%\sc_webdav.c %SANCHO%\sc_target.c %SANCHO%\sc_flatfield.c %SANCHO%\sc_dng.c %SANCHO%\sc_archive.c %SANCHO%\sc_data.c %LIBFT%\core\ft.c %LIBFT%\core\ft_companding.c %LIBFT%\science\ft_curve.c %LIBFT%\science\ft_emulsion.c %LIBFT%\core\ft_endian.c %LIBFT%\core\ft_focus.c %LIBFT%\core\ft_focus_io.c %LIBFT%\core\ft_focus_text.c %LIBFT%\core\ft_focusmap.c %LIBFT%\core\ft_geom.c %LIBFT%\core\ft_holder.c %LIBFT%\core\ft_job.c %LIBFT%\core\ft_maint.c %LIBFT%\core\ft_plan.c %LIBFT%\science\ft_pm_classic.c %LIBFT%\science\ft_pm_frontier.c %LIBFT%\science\ft_pm_lut3d.c %LIBFT%\science\ft_pm_stock.c %LIBFT%\core\ft_preview.c %LIBFT%\science\ft_print.c %LIBFT%\science\ft_print_file.c %LIBFT%\core\ft_progress.c %LIBFT%\science\ft_render.c %LIBFT%\science\ft_render_auto.c %LIBFT%\science\ft_resize.c %LIBFT%\core\ft_text.c %LIBFT%\core\ft_upload.c -lws2_32 -lm
