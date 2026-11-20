@echo off
REM SPDX-License-Identifier: GPL-2.0-or-later
REM Build ft.exe (32-bit!). See main.c header for why 32-bit.
REM The cl and the mingw line below list the same sources: ft\*.c, Sancho
REM (sancho\sources.mk), ftio's Windows side (io_scsi_win.c, io_host_win.c)
REM and the libft units ft links. tests/test_libft.py checks them against the Makefiles.
REM From Linux: build_mingw.sh runs the mingw line.
REM -static-libgcc keeps the binary self-contained (no libgcc dll needed).
REM LIBFT: path to the repo's libft directory (default ..\libft).
REM FTIO: ftio, the Windows transport and host calls (io_scsi_win.c,
REM io_host_win.c); SANCHO: the scanner handler.
if not defined LIBFT set LIBFT=..\libft
if not defined FTIO set FTIO=..\ftio
if not defined SANCHO set SANCHO=..\sancho
where cl >nul 2>nul
if %errorlevel%==0 (
    cl /O2 /Feft.exe /I%LIBFT%\core /I%LIBFT%\codec /I%LIBFT%\science /I%LIBFT%\plan /I%FTIO% /I%SANCHO% main.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c run_scan.c %FTIO%\io_scsi_win.c %FTIO%\io_host_win.c %SANCHO%\sc_connect.c %SANCHO%\sc_commands.c %SANCHO%\sc_firmware.c %SANCHO%\sc_message.c %SANCHO%\sc_motion.c %SANCHO%\sc_stream.c %SANCHO%\sc_scan.c %SANCHO%\sc_run.c %SANCHO%\sc_safety.c %SANCHO%\sc_maint.c %SANCHO%\sc_live.c %SANCHO%\sc_window.c %SANCHO%\sc_holder_code.c %LIBFT%\core\ft.c %LIBFT%\core\ft_geom.c %LIBFT%\core\ft_holder_code.c %LIBFT%\core\ft_endian.c %LIBFT%\core\ft_focus.c %LIBFT%\core\ft_focus_io.c %LIBFT%\core\ft_focus_text.c %LIBFT%\core\ft_preview.c %LIBFT%\core\ft_progress.c %LIBFT%\core\ft_plan.c %LIBFT%\core\ft_maint.c %LIBFT%\core\ft_upload.c
) else (
    i686-w64-mingw32-gcc -std=c99 -O2 -Wall -Wextra -static-libgcc -I%LIBFT%\core -I%LIBFT%\codec -I%LIBFT%\science -I%LIBFT%\plan -I%FTIO% -I%SANCHO% -o ft.exe main.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c run_scan.c %FTIO%\io_scsi_win.c %FTIO%\io_host_win.c %SANCHO%\sc_connect.c %SANCHO%\sc_commands.c %SANCHO%\sc_firmware.c %SANCHO%\sc_message.c %SANCHO%\sc_motion.c %SANCHO%\sc_stream.c %SANCHO%\sc_scan.c %SANCHO%\sc_run.c %SANCHO%\sc_safety.c %SANCHO%\sc_maint.c %SANCHO%\sc_live.c %SANCHO%\sc_window.c %SANCHO%\sc_holder_code.c %LIBFT%\core\ft.c %LIBFT%\core\ft_geom.c %LIBFT%\core\ft_holder_code.c %LIBFT%\core\ft_endian.c %LIBFT%\core\ft_focus.c %LIBFT%\core\ft_focus_io.c %LIBFT%\core\ft_focus_text.c %LIBFT%\core\ft_preview.c %LIBFT%\core\ft_progress.c %LIBFT%\core\ft_plan.c %LIBFT%\core\ft_maint.c %LIBFT%\core\ft_upload.c
)
