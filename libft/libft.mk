# SPDX-License-Identifier: GPL-2.0-or-later
# libft's components, lowest layer first. Include from a consumer's
# Makefile after setting LIBFT (the path to libft/).
LIBFT_DIRS = core codec science plan host
LIBFT_INC = $(addprefix -I$(LIBFT)/,$(LIBFT_DIRS))
LIBFT_H = $(foreach d,$(LIBFT_DIRS),$(wildcard $(LIBFT)/$(d)/*.h))
