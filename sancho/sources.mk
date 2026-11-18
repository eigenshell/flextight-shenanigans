# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's library sources, the one list. Names are relative to sancho/;
# ft/Makefile adds the ../sancho/ prefix. Only variables here, no rules:
# an including Makefile keeps its own default target.
SANCHO_UNITS = sc_connect.c sc_commands.c sc_firmware.c sc_message.c \
	sc_motion.c sc_stream.c sc_scan.c sc_run.c sc_safety.c sc_maint.c \
	sc_live.c sc_window.c sc_holder_code.c
# the queue, its ledger and the session lock, with their threads, and
# the WebDAV target and upload: in libsancho.a only (ftwebd links them;
# ft does not, so ft/build.bat stays without threads)
SANCHO_HOST_UNITS = sc_thread.c sc_queue.c sc_ledger.c sc_session.c \
	sc_focusmap.c sc_webdav.c sc_target.c sc_flatfield.c \
	sc_dng.c sc_archive.c sc_data.c
