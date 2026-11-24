TOP_DIR=../..
MODULE_NAME=lvplay
MODULE_OBJS=lvplay.o

# Build ID = `git describe` (the same command as the deploy manifest, so the ID in the log matches the deployed tag).
# Commit and tag before make. When the ID changes (new tag/commit, -dirty), lvplay.o is rebuilt (.build_id).
LVPLAY_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVPLAY_BUILD='"$(LVPLAY_BUILD)"'
$(shell echo '$(LVPLAY_BUILD)' | cmp -s - .build_id || echo '$(LVPLAY_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvplay.o: .build_id
