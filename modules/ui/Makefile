TOP_DIR=../..
MODULE_NAME=ui
MODULE_OBJS=ui.o qmenu.o   # qmenu.o: quick menu on the RATE button

# Build ID = `git describe` (as in lvplay/lvfix), so the ID in the log matches the deployed tag.
UI_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DUI_BUILD='"$(UI_BUILD)"'
$(shell echo '$(UI_BUILD)' | cmp -s - .build_id || echo '$(UI_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

ui.o qmenu.o: .build_id
