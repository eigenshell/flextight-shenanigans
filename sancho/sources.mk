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
