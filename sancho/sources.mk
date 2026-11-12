# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's library sources, the one list. Names are relative to sancho/;
# ft/Makefile adds the ../sancho/ prefix. Only variables here, no rules:
# an including Makefile keeps its own default target.
SANCHO_UNITS = sc_connect.c sc_commands.c sc_firmware.c sc_message.c \
	sc_motion.c sc_stream.c sc_scan.c sc_run.c sc_safety.c sc_maint.c \
	sc_live.c
