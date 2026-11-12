@echo off
REM SPDX-License-Identifier: GPL-2.0-or-later
REM Build ftwebd.exe with mingw (posix threads: winlibs "posix" builds).
REM -static links winpthreads in, so the exe needs no dll beside it.
REM LIBFT: path to the repo's libft directory (default ..\..\libft).
if not defined LIBFT set LIBFT=..\..\libft
REM libft: the job file and its checks, and strip.print's parser (it
REM knows the emulsions, so the print chain links too).
gcc -std=c99 -O2 -Wall -Wextra -static -I%LIBFT%\core -I%LIBFT%\codec -I%LIBFT%\science -I%LIBFT%\plan -I%LIBFT%\host -o ftwebd.exe ftwebd.c http.c task.c batch.c proc_win.c %LIBFT%\core\ft.c %LIBFT%\core\ft_holder.c %LIBFT%\core\ft_focus.c %LIBFT%\core\ft_focus_io.c %LIBFT%\core\ft_focus_text.c %LIBFT%\core\ft_job.c %LIBFT%\core\ft_text.c %LIBFT%\core\ft_plan.c %LIBFT%\science\ft_print_file.c %LIBFT%\science\ft_emulsion.c %LIBFT%\science\ft_print.c %LIBFT%\science\ft_pm_classic.c %LIBFT%\science\ft_pm_frontier.c %LIBFT%\science\ft_pm_lut3d.c %LIBFT%\science\ft_pm_stock.c %LIBFT%\science\ft_curve.c %LIBFT%\science\ft_render.c %LIBFT%\science\ft_render_auto.c %LIBFT%\science\ft_resize.c -lws2_32 -lm
