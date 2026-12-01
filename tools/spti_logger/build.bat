@echo off
REM SPDX-License-Identifier: GPL-2.0-or-later
cl /LD /O2 hook.c fmt.c /Fe:ft_hook.dll
cl /O2 inject.c
cl /O2 uiev.c
