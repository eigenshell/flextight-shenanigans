# SPDX-License-Identifier: GPL-2.0-or-later
# Only variables here, no rules: an including
# Makefile keeps its own default target.
SANCHO_SETUP_UNITS = setup/sc_record.c setup/sc_config.c setup/sc_setup.c
SANCHO_MICROCODE_UNITS = setup/sc_microcode_store.c setup/sc_microcode.c
SANCHO_UPDATE_UNITS = update/sc_update.c update/sc_slot.c
SANCHO_UPDATE_PSA_UNITS = update/sc_update_psa.c
