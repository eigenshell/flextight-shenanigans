# SPDX-License-Identifier: GPL-2.0-or-later
ARCHIVE_BUILD_DIR = build/archive
define archive_from_prerequisites
@mkdir -p $(ARCHIVE_BUILD_DIR)
rm -f $(ARCHIVE_BUILD_DIR)/$(@F)
$(AR) rcs $(ARCHIVE_BUILD_DIR)/$(@F) $^
mv $(ARCHIVE_BUILD_DIR)/$(@F) $@
endef
