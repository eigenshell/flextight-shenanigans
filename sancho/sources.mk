# SPDX-License-Identifier: GPL-2.0-or-later
SANCHO_SETUP_UNITS = setup/sc_record.c setup/sc_config.c setup/sc_setup.c
SANCHO_MICROCODE_UNITS = setup/sc_microcode_store.c
SANCHO_UPDATE_UNITS = update/sc_update.c update/sc_slot.c
SANCHO_UPDATE_PSA_UNITS = update/sc_update_psa.c
SANCHO_APP_UNITS = app/sc_outputs.c app/sc_scanner.c app/sc_microcode.c \
	app/sc_app.c app/sc_tls.c app/sc_server.c
SANCHO_APP_PORTAL_UNITS = app/sc_portal.c
SANCHO_APP_FAKE_PORTAL_UNITS = app/sc_fake_portal.c
SANCHO_APP_SETUP_UNITS = setup/sc_record.c $(SANCHO_MICROCODE_UNITS)
