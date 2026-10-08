TOP_DIR=../..
MODULE_NAME=lvdbg
MODULE_OBJS=lvdbg.o

# ID buildu = `git describe` (jako lvfix/ui)
LVDBG_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVDBG_BUILD='"$(LVDBG_BUILD)"'
$(shell echo '$(LVDBG_BUILD)' | cmp -s - .build_id || echo '$(LVDBG_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvdbg.o: .build_id
