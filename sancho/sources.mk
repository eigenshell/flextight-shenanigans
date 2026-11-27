# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's portable units outside libsancho.a, the one list for
# sancho/Makefile (their tests) and server/Makefile (ftwebd_fake); the Pico
# firmware (pico/CMakeLists.txt) names its own. Only variables here, no
# rules: an including Makefile keeps its own default target.
# the Wi-Fi setup core (setup spec Part A)
SANCHO_SETUP_UNITS = sc_record.c sc_config.c sc_setup.c
# the microcode step (setup spec Part C): the scanner section and the
# step's API without HTTP; with SANCHO_SETUP_UNITS' sc_record.c and
# libft's ft_sha256 + ft_microcode
SANCHO_MICROCODE_UNITS = sc_microcode_store.c sc_microcode.c
# Sancho's own update (update spec): the manifest, the slot writer and
# the states, no crypto of its own. Its SHA-256 and signature check on
# mbedTLS, sc_update_psa.c, are listed apart: whoever links mbedTLS
# compiles them (test/test_update, ftwebd_fake; the Pico later)
SANCHO_UPDATE_UNITS = sc_update.c sc_slot.c
SANCHO_UPDATE_PSA_UNITS = sc_update_psa.c
