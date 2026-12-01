# SPDX-License-Identifier: GPL-2.0-or-later
LIBFT_DIRS = core codec science plan
LIBFT_INC = $(addprefix -I$(LIBFT)/,$(LIBFT_DIRS))
LIBFT_H = $(foreach d,$(LIBFT_DIRS),$(wildcard $(LIBFT)/$(d)/*.h))
LIBFT_STACK_FRAME_LIMIT = -Wframe-larger-than=65536
