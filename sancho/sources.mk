# SPDX-License-Identifier: GPL-2.0-or-later
SANCHO_SETUP_UNITS = setup/sc_record.c setup/sc_config.c setup/sc_setup.c
SANCHO_MICROCODE_UNITS = setup/sc_microcode_store.c
SANCHO_APP_UNITS = app/sc_outputs.c app/sc_scanner.c app/sc_microcode.c \
	app/sc_app.c app/sc_tls.c app/sc_tls_buffers.c app/sc_server.c \
	app/sc_machine_names.c app/sc_portal.c
SANCHO_SIMULATED_SCANNER = simulated/simulated_scanner.c
SANCHO_EMULATED_HOST = emulated/emulated_host.c
SANCHO_EMULATED_SCANNER = emulated/emulated_scanner.c $(SANCHO_EMULATED_HOST)
SANCHO_APP_SETUP_UNITS = $(SANCHO_SETUP_UNITS) $(SANCHO_MICROCODE_UNITS)
SANCHO_PICO_SCSI_ON_THE_EMULATED_BUS = pico/io_scsi_pico.c \
	pico/sc_pico_scsi.c pico/sc_pico_bus_diary.c pico/test/emulated_bus.c
