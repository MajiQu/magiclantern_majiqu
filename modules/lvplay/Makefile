TOP_DIR=../..
MODULE_NAME=lvplay
MODULE_OBJS=lvplay.o

# ID buildu = `git describe` (stejny prikaz jako tools/deploy_manifest.sh => tag v logu sedi na deploy_history).
# Postup: commit -> tag -> make. Pri zmene ID (novy tag/commit, -dirty) se lvplay.o preklada znovu (.build_id).
LVPLAY_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVPLAY_BUILD='"$(LVPLAY_BUILD)"'
$(shell echo '$(LVPLAY_BUILD)' | cmp -s - .build_id || echo '$(LVPLAY_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvplay.o: .build_id
