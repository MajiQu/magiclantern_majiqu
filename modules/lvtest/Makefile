TOP_DIR=../..
MODULE_NAME=lvtest
MODULE_OBJS=lvtest.o

# ID buildu = `git describe` (jako lvfix/lvplay/lvdbg)
LVTEST_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVTEST_BUILD='"$(LVTEST_BUILD)"'
$(shell echo '$(LVTEST_BUILD)' | cmp -s - .build_id || echo '$(LVTEST_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvtest.o: .build_id cscan_core.c lvtest_ext.c   # CS1: jadro Clip scan je vlozene (#include); UK9: lvtest_ext.c taky
