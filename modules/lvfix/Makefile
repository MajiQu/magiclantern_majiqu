TOP_DIR=../..
MODULE_NAME=lvfix
MODULE_OBJS=lvfix.o

# ID buildu = `git describe` (stejny prikaz jako tools/deploy_manifest.sh => tag v logu sedi na deploy_history).
# Postup: commit -> tag -> make. Pri zmene ID (novy tag/commit, -dirty) se lvfix.o preklada znovu (.build_id).
LVFIX_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVFIX_BUILD='"$(LVFIX_BUILD)"'
$(shell echo '$(LVFIX_BUILD)' | cmp -s - .build_id || echo '$(LVFIX_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvfix.o: .build_id
