# SPDX-License-Identifier: GPL-2.0-or-later
IS_SANITIZER_BUILD = $(findstring -fsanitize,$(CFLAGS))
OUT := $(if $(IS_SANITIZER_BUILD),build/sanitized/)
WRITE_HEADER_DEPENDENCIES_AS_RULES = -MMD
ADD_EMPTY_RULE_PER_HEADER_SO_A_DELETED_ONE_IS_NO_ERROR = -MP
DEPFLAGS = $(WRITE_HEADER_DEPENDENCIES_AS_RULES) \
	$(ADD_EMPTY_RULE_PER_HEADER_SO_A_DELETED_ONE_IS_NO_ERROR)
link_prerequisites = $(CC) $(CFLAGS) -o $@ $(filter %.o,$^) $(filter %.a,$^)

QUICK_TO_COMPILE = -O0 -U_FORTIFY_SOURCE
quick_if_sanitized_test = $(if $(OUT),$(if \
	$(findstring test/,$<),$(QUICK_TO_COMPILE)))

$(OUT)%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(UNIT_CFLAGS) $(quick_if_sanitized_test) \
		-c -o $@ $<

ifneq ($(OUT),)
%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(PLAIN_CFLAGS) $(DEPFLAGS) $(UNIT_CFLAGS) -c -o $@ $<
endif

.SECONDARY:
